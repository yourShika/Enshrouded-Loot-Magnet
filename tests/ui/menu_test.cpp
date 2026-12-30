// The loot menu without a GPU: key filter and window subclass, state machine on MenuState, search
// field, layout, labels, the old minimap (contract 7.4) and the LootUi interface.
// Moved from tests/loot_menu_test.cpp of Enshrouded Minimap Plus, commit 0c9796b (MIT). What is gone
// with the old shared block: heartbeat, "not loaded", block validation and the published position.
//
//   menu_test.exe <empty or missing folder>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "config/file_io.h"
#include "config/key_names.h"
#include "menu/game_input.h"
#include "menu/legacy_minimap.h"
#include "menu/loot_menu.h"
#include "menu/menu_labels.h"
#include "test_common.h"

namespace
{
    using GameInput::Mode;
    using Test::Check;

    // lParam for WM_KEYDOWN/WM_KEYUP/WM_CHAR: scan code in bits 16-23, repeat flag bit 30.
    LPARAM KeyParam(std::uint32_t scan, bool repeat = false, bool extended = false)
    {
        return static_cast<LPARAM>((scan & 0xFF) << 16) | (extended ? (1 << 24) : 0) | (repeat ? (1 << 30) : 0) | 1;
    }

    constexpr std::uint32_t kScanSpace = 0x39, kScanW = 0x11, kScanEsc = 0x01, kScanF9 = 0x43, kScanUp = 0x48, kScan1 = 0x02, kScanEnter = 0x1C;

    // Contract 7.3, written down a second time on purpose.
    bool AllowedInMenu(std::uint32_t vk)
    {
        for (std::uint32_t key : { VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN, VK_SPACE, VK_TAB, VK_PRIOR, VK_NEXT, VK_DELETE, VK_ESCAPE,
                 VK_NUMPAD8, VK_NUMPAD2, VK_NUMPAD5, VK_BACK, VK_F9 })
            if (vk == key)
                return true;
        return false;
    }
    bool AllowedAsText(std::uint32_t vk) { return (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == VK_SPACE; }

    void TestKeySets()
    {
        std::printf("key sets (contract 7.3)\n");
        bool blocked = true, closed = true, menu = true, search = true;
        for (std::uint32_t vk = 0; vk < 256; ++vk)
        {
            blocked &= !GameInput::IsMenuKey(vk, VK_F9, Mode::Blocked);
            closed &= GameInput::IsMenuKey(vk, VK_F9, Mode::Closed) == (vk == VK_F9);
            menu &= GameInput::IsMenuKey(vk, VK_F9, Mode::Menu) == AllowedInMenu(vk);
            search &= GameInput::IsMenuKey(vk, VK_F9, Mode::Search) == (AllowedInMenu(vk) || AllowedAsText(vk));
        }
        Check(blocked, "closed and not able to open: no key at all");
        Check(closed, "closed: only the menu key, of all 256 keys");
        Check(menu, "open: exactly the listed keys, of all 256 keys");
        Check(search, "search field: letters, digits and space on top, of all 256 keys");
        for (Mode mode : { Mode::Closed, Mode::Menu, Mode::Search })
            for (std::uint32_t vk : { VK_F7, VK_F10, VK_ADD, VK_SUBTRACT, VK_OEM_PLUS, VK_OEM_MINUS, VK_MULTIPLY })
                Check(!GameInput::IsMenuKey(vk, VK_F9, mode), "never a key of the menu: " + std::to_string(vk));
        Check(GameInput::IsRepeatKey(VK_DOWN) && GameInput::IsRepeatKey(VK_NUMPAD2) && GameInput::IsRepeatKey(VK_BACK) && GameInput::IsRepeatKey(VK_NEXT) &&
            !GameInput::IsRepeatKey(VK_SPACE) && !GameInput::IsRepeatKey(VK_RETURN) && !GameInput::IsRepeatKey(VK_RIGHT) && !GameInput::IsRepeatKey('A'),
            "auto-repeat only for up, down, page up, page down and Backspace");
    }

    void TestKeyFilter()
    {
        std::printf("key filter\n");
        GameInput::KeyFilter f;
        f.SetOpenKey(VK_F9);

        // Closed: only the open key is taken.
        GameInput::FilterResult r = f.OnKeyDown('W', KeyParam(kScanW), Mode::Closed);
        Check(!r.swallow && r.pressVk == 0, "closed: W passes, no press");
        Check(!f.OnKeyUp('W', KeyParam(kScanW)), "closed: W up passes");
        r = f.OnKeyDown(VK_SPACE, KeyParam(kScanSpace), Mode::Closed);
        Check(!r.swallow, "closed: Space passes");
        Check(!f.OnChar(KeyParam(kScanSpace)), "closed: Space char passes");
        Check(!f.OnKeyUp(VK_SPACE, KeyParam(kScanSpace)), "closed: Space up passes");
        r = f.OnKeyDown(VK_F9, KeyParam(kScanF9), Mode::Closed);
        Check(r.swallow && r.pressVk == VK_F9, "closed: F9 swallowed with a press");
        r = f.OnKeyDown(VK_F9, KeyParam(kScanF9, true), Mode::Closed);
        Check(r.swallow && r.pressVk == 0, "F9 auto-repeat swallowed without a press");
        Check(f.OnKeyUp(VK_F9, KeyParam(kScanF9)), "F9 up swallowed (its down was)");

        // Open: menu keys swallowed, WASD passes.
        r = f.OnKeyDown(VK_UP, KeyParam(kScanUp, false, true), Mode::Menu);
        Check(r.swallow && r.pressVk == VK_UP, "open: Up swallowed with a press");
        r = f.OnKeyDown(VK_UP, KeyParam(kScanUp, true, true), Mode::Menu);
        Check(r.swallow && r.pressVk == VK_UP, "open: Up auto-repeat gives presses");
        Check(f.OnKeyUp(VK_UP, KeyParam(kScanUp, false, true)), "open: Up up swallowed");
        r = f.OnKeyDown(VK_SPACE, KeyParam(kScanSpace), Mode::Menu);
        Check(r.swallow && r.pressVk == VK_SPACE, "open: Space swallowed with a press");
        Check(f.OnChar(KeyParam(kScanSpace)), "open: the Space WM_CHAR is swallowed too");
        r = f.OnKeyDown(VK_SPACE, KeyParam(kScanSpace, true), Mode::Menu);
        Check(r.swallow && r.pressVk == 0, "open: Space auto-repeat gives no press");
        Check(f.OnKeyUp(VK_SPACE, KeyParam(kScanSpace)), "open: Space up swallowed");
        r = f.OnKeyDown('W', KeyParam(kScanW), Mode::Menu);
        Check(!r.swallow && r.pressVk == 0, "open: W passes (walking stays possible)");
        Check(!f.OnChar(KeyParam(kScanW)), "open: W char passes");
        Check(!f.OnKeyUp('W', KeyParam(kScanW)), "open: W up passes");
        r = f.OnKeyDown('W', KeyParam(kScanW), Mode::Search);
        Check(r.swallow && r.pressVk == 'W' && f.OnChar(KeyParam(kScanW)) && f.OnKeyUp('W', KeyParam(kScanW)), "search field: W is text, key and char swallowed");
        // Changed: digits were direct row keys in the old menu; the contract gives them back to the game.
        r = f.OnKeyDown('1', KeyParam(kScan1), Mode::Menu);
        Check(!r.swallow && !f.OnChar(KeyParam(kScan1)), "open: digit 1 passes, it is no longer a row key");
        f.OnKeyUp('1', KeyParam(kScan1));

        // A key held before the menu opened stays with the game (no stuck key).
        f.Clear();
        r = f.OnKeyDown(VK_SPACE, KeyParam(kScanSpace), Mode::Closed);
        Check(!r.swallow, "held Space: first down went to the game");
        r = f.OnKeyDown(VK_SPACE, KeyParam(kScanSpace, true), Mode::Menu);
        Check(!r.swallow && r.pressVk == 0, "held Space: repeats after opening still go to the game");
        Check(!f.OnRawKey(VK_SPACE, false, Mode::Menu), "held Space: raw repeats go to the game");
        Check(!f.OnKeyUp(VK_SPACE, KeyParam(kScanSpace)), "held Space: its up goes to the game");
        Check(!f.OnRawKey(VK_SPACE, true, Mode::Menu), "held Space: raw up goes to the game");

        // A key swallowed while open keeps being swallowed after closing until its up.
        r = f.OnKeyDown(VK_ESCAPE, KeyParam(kScanEsc), Mode::Menu);
        Check(r.swallow && r.pressVk == VK_ESCAPE, "open: Esc swallowed with a press");
        r = f.OnKeyDown(VK_ESCAPE, KeyParam(kScanEsc, true), Mode::Closed);
        Check(r.swallow && r.pressVk == 0, "closed meanwhile: Esc repeat still swallowed, no press");
        Check(f.OnKeyUp(VK_ESCAPE, KeyParam(kScanEsc)), "closed meanwhile: Esc up swallowed");
        Check(!f.OnKeyUp(VK_ESCAPE, KeyParam(kScanEsc)), "a second Esc up passes");

        // Enter: the chat must not open while the menu is open.
        r = f.OnKeyDown(VK_RETURN, KeyParam(kScanEnter), Mode::Menu);
        Check(r.swallow, "open: Enter swallowed");
        Check(f.OnChar(KeyParam(kScanEnter)), "open: Enter char swallowed");
        Check(f.OnKeyUp(VK_RETURN, KeyParam(kScanEnter)), "open: Enter up swallowed");
        r = f.OnKeyDown('1', KeyParam(kScan1), Mode::Closed);
        Check(!r.swallow && !f.OnChar(KeyParam(kScan1)), "closed: digit and its char pass");
        f.OnKeyUp('1', KeyParam(kScan1));

        // Raw input.
        f.Clear();
        Check(f.OnRawKey(VK_SPACE, false, Mode::Menu), "raw: Space down swallowed while open");
        Check(f.RawHeldAny(), "raw: held state tracked");
        Check(f.OnRawKey(VK_SPACE, false, Mode::Menu), "raw: typematic repeat swallowed");
        Check(f.OnRawKey(VK_SPACE, true, Mode::Closed), "raw: its up swallowed even after closing");
        Check(!f.RawHeldAny(), "raw: nothing held afterwards");
        Check(!f.OnRawKey(VK_SPACE, true, Mode::Menu), "raw: an up without a swallowed down passes");
        Check(!f.OnRawKey('W', false, Mode::Menu), "raw: W passes while open");
        Check(f.OnRawKey('W', false, Mode::Search) && f.OnRawKey('W', true, Mode::Search), "raw: W is taken in the search field");
        Check(!f.OnRawKey(VK_SPACE, false, Mode::Closed), "raw: Space passes while closed");
        Check(f.OnRawKey(VK_F9, false, Mode::Closed), "raw: the open key is taken while closed");
        Check(f.OnRawKey(VK_F9, true, Mode::Menu), "raw: and its up");
        Check(!f.OnRawKey(255, false, Mode::Menu), "raw: fake key 255 passes");

        // Focus loss forgets held keys.
        f.OnKeyDown(VK_DOWN, KeyParam(0x50, false, true), Mode::Menu);
        f.OnRawKey(VK_DOWN, false, Mode::Menu);
        f.Clear();
        Check(!f.OnKeyUp(VK_DOWN, KeyParam(0x50, false, true)) && !f.RawHeldAny(), "Clear: no held key remains");

        // The menu cannot open: its key goes to the game, but still gives a press (for the log).
        f.Clear();
        r = f.OnKeyDown(VK_F9, KeyParam(kScanF9), Mode::Blocked);
        Check(!r.swallow && r.pressVk == VK_F9 && !f.OnChar(KeyParam(kScanF9)), "blocked: F9 reaches the game and gives a press");
        r = f.OnKeyDown(VK_F9, KeyParam(kScanF9, true), Mode::Menu);
        Check(!r.swallow && r.pressVk == 0 && !f.OnKeyUp(VK_F9, KeyParam(kScanF9)), "blocked: it stays with the game until its up");

        // A menu key with auto-repeat, held down.
        f.SetOpenKey(VK_PRIOR);
        Check(f.OnKeyDown(VK_PRIOR, KeyParam(0x49, false, true), Mode::Closed).pressVk == VK_PRIOR, "open key Page Up: a press");
        r = f.OnKeyDown(VK_PRIOR, KeyParam(0x49, true, true), Mode::Menu);
        Check(r.swallow && r.pressVk == 0, "held: does not close the menu again");
        Check(f.OnKeyDown(VK_PRIOR, KeyParam(0x49, true, true), Mode::Search).pressVk == VK_PRIOR, "held in the list: goes on paging");
        f.OnKeyUp(VK_PRIOR, KeyParam(0x49, false, true));

        // Configured open key.
        f.SetOpenKey(VK_F6);
        r = f.OnKeyDown(VK_F9, KeyParam(kScanF9), Mode::Closed);
        Check(!r.swallow, "open key F6: F9 passes while closed");
        r = f.OnKeyDown(VK_F6, KeyParam(0x40), Mode::Closed);
        Check(r.swallow && r.pressVk == VK_F6, "open key F6: F6 swallowed with a press");
        f.OnKeyUp(VK_F6, KeyParam(0x40));
    }

    // ------------------------------------------------------------------ polling without the subclass

    SHORT g_keyState[256] = {};
    int g_stateCalls = 0;
    SHORT WINAPI FakeKeyState(int vk)
    {
        ++g_stateCalls;
        const SHORT value = g_keyState[vk];
        g_keyState[vk] = static_cast<SHORT>(value & 0x8000);   // the "pressed since" bit is read once
        return value;
    }

    void TestPollerAndRing()
    {
        std::printf("polling and ring\n");
        GameInput::KeyPoller poller;
        std::vector<std::uint32_t> presses;
        const std::uint32_t keys[] = { VK_F9, VK_NUMPAD8 };
        const auto poll = [&](bool foreground) {
            presses.clear();
            poller.Poll(keys, 2, foreground, &FakeKeyState, [&](std::uint32_t vk) { presses.push_back(vk); });
        };
        g_keyState[VK_F9] = 1;
        poll(true);
        Check(presses.empty(), "the first poll drops an old press");
        g_keyState[VK_F9] = static_cast<SHORT>(0x8001);
        poll(true);
        Check(presses.size() == 1 && presses[0] == VK_F9, "down: one press");
        poll(true);
        Check(presses.empty(), "held: no further press");
        g_keyState[VK_F9] = 0;
        poll(true);
        g_keyState[VK_F9] = 1;
        poll(true);
        Check(presses.size() == 1, "a tap between two polls counts");
        g_stateCalls = 0;
        g_keyState[VK_F9] = static_cast<SHORT>(0x8001);
        poll(false);
        Check(presses.empty() && g_stateCalls == 0, "not in front: no key is read at all");
        g_keyState[VK_F9] = 1;
        poll(true);
        Check(presses.empty(), "back in front: one 'pressed since' bit is thrown away");
        g_keyState[VK_F9] = static_cast<SHORT>(0x8001);
        poll(true);
        Check(presses.size() == 1, "then presses count again");

        std::uint32_t vk = 0;
        while (GameInput::PopPress(vk)) {}
        for (std::uint32_t i = 1; i <= 100; ++i)
            GameInput::PushPress(i);
        std::uint32_t count = 0;
        bool ordered = true;
        while (GameInput::PopPress(vk))
            ordered &= vk == ++count;
        Check(count == 64 && ordered, "ring: 64 presses in order, the rest is dropped");
        GameInput::PushPress(0);
        GameInput::PushPress(256);
        Check(!GameInput::PopPress(vk), "ring: invalid keys are ignored");
    }

    // ------------------------------------------------------------------ state machine

    using EmbervaleLoot::MenuState;

    void InitState(MenuState& s)
    {
        std::memset(&s, 0, sizeof(s));
        s.enabledMask = 0x6;
        s.availableMask = 0xF;
        s.effectiveMask = 0x6;
        s.mode = EmbervaleLoot::kModeSolo;
        s.playerKnown = 1;
    }

    // The collecting side of the toggle protocol.
    void WorkerAck(MenuState& s)
    {
        for (int r = 0; r < EmbervaleLoot::kRowCount; ++r)
        {
            const std::uint32_t delta = static_cast<std::uint32_t>(s.toggleRequests[r] - s.ackedRequests[r]);
            if (delta >= 1 && delta <= 16 && (delta & 1) && EmbervaleLoot::ReasonAllowsEdit(EmbervaleLoot::RowReason(s.reasons, r)))
                s.enabledMask ^= (1 << r);
            s.ackedRequests[r] = s.toggleRequests[r];
        }
        s.stateSeq = s.stateSeq + 1;
    }

    void TestMenuCore()
    {
        std::printf("menu state machine\n");
        using LootMenu::MenuCore;
        MenuState s;
        std::uint32_t now = 50000;
        InitState(s);
        MenuCore m;
        const auto key = [&](std::uint32_t vk, std::uint32_t at, bool canOpen = true) { m.HandleKey(vk, VK_F9, at, canOpen, s); };
        // The old direct keys 1-4 are gone (contract 7.3): go to the row, then Space.
        const auto toggleRow = [&](int row, std::uint32_t at) {
            while (m.Selected() != row)
                key(VK_DOWN, at);
            key(VK_SPACE, at);
        };

        key(VK_F9, now, false);
        Check(!m.IsOpen(), "F9 does not open while a cursor UI is up / no player");
        key(VK_F9, now);
        Check(m.IsOpen() && m.KeyMode(true) == Mode::Menu, "F9 opens");
        m.ReadState(s, now);
        Check(m.ModeLabel() == MenuLabels::kModeSolo, "mode line Solo");

        // Selection wraps; Numpad 2 is "down".
        Check(m.Selected() == 0, "row 1 selected first");
        key(VK_UP, now);
        Check(m.Selected() == 3, "Up wraps to row 4");
        key(VK_NUMPAD2, now);
        Check(m.Selected() == 0 && s.toggleRequests[1] == 0, "Numpad 2 moves down and toggles nothing");
        for (std::uint32_t digit = '1'; digit <= '4'; ++digit)
            key(digit, now);
        Check(s.toggleRequests[0] + s.toggleRequests[1] + s.toggleRequests[2] + s.toggleRequests[3] == 0, "digits toggle nothing");
        key(VK_DOWN, now);
        Check(m.Selected() == 1, "Down selects row 2");

        // Space toggles the selected row: one request, pending display, then the ack.
        LootMenu::RowView v = m.Row(1, now);
        Check(!v.locked && v.on && v.stateLabel == MenuLabels::kStateOn, "row 2 on by default");
        key(VK_SPACE, now);
        Check(s.toggleRequests[1] == 1, "Space sent one toggle request for row 2");
        v = m.Row(1, now + 10);
        Check(v.pending && !v.on && v.stateLabel == MenuLabels::kStateOff, "pending: row 2 shows the flipped state");
        m.ReadState(s, now + 50);
        Check(m.Row(1, now + 60).pending, "still pending before the ack");
        WorkerAck(s);
        m.ReadState(s, now + 100);
        v = m.Row(1, now + 100);
        Check(!v.pending && !v.on && ((s.enabledMask >> 1) & 1) == 0, "after the ack: row 2 off from the state");

        // Knob slides over 120 ms after a change.
        m.Tick(now + 100);
        const float k0 = m.Row(1, now + 100).knob;
        m.Tick(now + 160);
        const float k1 = m.Row(1, now + 160).knob;
        const float k2 = m.Row(1, now + 400).knob;
        Check(k2 <= 0.001f && k1 <= k0 + 1e-6f, "knob slides to the left and stops");

        // Pending times out after 1.5 s without an ack.
        now += 1000;
        toggleRow(0, now);
        Check(s.toggleRequests[0] == 1, "row 1 toggled");
        Check(m.Row(0, now + 100).on, "row 1 shows on while pending");
        Check(m.Row(1, now + 100).stateLabel == MenuLabels::kStateIncluded, "row 2 shows 'inbegriffen' while row 1 is on");
        Check(!m.Row(0, now + 1600).on, "no ack within 1.5 s: back to the saved state");
        WorkerAck(s);
        m.ReadState(s, now + 1700);
        m.Tick(now + 1700);
        Check(m.Row(0, now + 1700).on, "late ack: row 1 on from the state");
        Check(m.Row(1, now + 1700).stateLabel == MenuLabels::kStateIncluded, "row 2 'inbegriffen' from the state");

        // Two presses before an ack: two requests, display back to the original.
        now += 2000;
        toggleRow(2, now);
        toggleRow(2, now + 20);
        Check(s.toggleRequests[2] == 2 && m.Row(2, now + 30).on, "double press: 2 requests, row 3 shows on again");
        WorkerAck(s);
        m.ReadState(s, now + 50);
        Check(((s.enabledMask >> 2) & 1) == 1 && m.Row(2, now + 60).on, "even delta: row 3 unchanged");

        // Locked rows: selectable, not toggleable, flash.
        s.reasons = EmbervaleLoot::kReasonUnsafe << 12;
        s.availableMask = 0x7;
        m.ReadState(s, now + 100);
        v = m.Row(3, now + 100);
        Check(v.locked && v.reasonLabel == MenuLabels::kStateUnsafe, "row 4 locked: 'Nicht sicher - deaktiviert'");
        const LONG before = s.toggleRequests[3];
        toggleRow(3, now + 100);
        Check(s.toggleRequests[3] == before && m.Selected() == 3, "locked row sends no request");
        Check(m.Row(3, now + 200).flash && !m.Row(3, now + 500).flash, "locked row flashes for 300 ms");
        s.reasons = 0;                                   // not available, no reason: still arming
        m.ReadState(s, now + 600);
        Check(!m.Row(3, now + 600).locked && m.Row(3, now + 600).reasonLabel == MenuLabels::kStateStarting,
            "unavailable without reason: can be switched, with the starting hint");

        // Only hard failures lock a row. Every other reason is a hint and the choice is saved.
        const struct { LONG reason; std::uint16_t label; bool locked; } reasons[] = {
            { EmbervaleLoot::kReasonClient, MenuLabels::kNoLabel, false }, { EmbervaleLoot::kReasonSiteFailed, MenuLabels::kStateError, true },
            { EmbervaleLoot::kReasonConflict, MenuLabels::kStateConflict, true }, { EmbervaleLoot::kReasonStarting, MenuLabels::kStateStarting, false },
            { EmbervaleLoot::kReasonUnsafe, MenuLabels::kStateUnsafe, true }, { EmbervaleLoot::kReasonNoLocalPlayer, MenuLabels::kStateNoPlayer, false },
            { EmbervaleLoot::kReasonWaiting, MenuLabels::kStateWaiting, false }, { EmbervaleLoot::kReasonRestart, MenuLabels::kStateRestart, false },
            { EmbervaleLoot::kReasonListPaused, MenuLabels::kStateListPaused, false } };
        static_assert(sizeof(reasons) / sizeof(reasons[0]) == EmbervaleLoot::kReasonLast, "every reason but kReasonOk is listed");
        now += 100000;
        for (const auto& rr : reasons)
        {
            now += 5000;
            s.reasons = rr.reason * 0x1111;
            s.availableMask = rr.reason == EmbervaleLoot::kReasonWaiting ? 0xF : 0;
            s.effectiveMask = 0;
            m.ReadState(s, now);
            const std::string name = "reason " + std::to_string(rr.reason);
            bool all = true;
            for (int r = 0; r < 4; ++r)
            {
                const LootMenu::RowView row = m.Row(r, now);
                all &= row.locked == rr.locked && row.reasonLabel == rr.label && row.elsewhere == (rr.reason == EmbervaleLoot::kReasonClient) && row.on == (((s.enabledMask >> r) & 1) != 0);
            }
            Check(all, name + ": its German text, the saved state, locked only for hard failures (every row)");
            const LONG mask = s.enabledMask;
            bool sent = true;
            for (int r = 0; r < 4; ++r)
            {
                const LONG requests = s.toggleRequests[r];
                const bool wasOn = m.Row(r, now).on;
                const bool accepted = m.Toggle(r, now, s);
                sent &= accepted == !rr.locked && s.toggleRequests[r] == requests + (accepted ? 1 : 0) && m.Row(r, now).on == (accepted ? !wasOn : wasOn);
            }
            Check(sent, name + ": one request per row when it may change, none when locked");
            WorkerAck(s);
            m.ReadState(s, now + 100);
            bool kept = s.enabledMask == (rr.locked ? mask : (mask ^ 0xF));
            for (int r = 0; r < 4; ++r)
                kept &= !m.Row(r, now + 100).pending && m.Row(r, now + 100).on == (((s.enabledMask >> r) & 1) != 0) && m.Row(r, now + 100).reasonLabel == rr.label;
            Check(kept && s.effectiveMask == 0, name + ": after the ack the choice is saved, the hint stays, nothing became effective");
            s.enabledMask = mask;
        }
        now += 1000;
        m.Tick(now);
        s.enabledMask = 0x7;
        s.reasons = EmbervaleLoot::kReasonClient * 0x1111;
        s.availableMask = 0;
        m.ReadState(s, now);
        Check(m.Row(1, now).stateLabel == MenuLabels::kStateIncluded, "row 2 stays 'inbegriffen' while row 1 is on, also without effect");
        s.mode = EmbervaleLoot::kModeClient;
        m.ReadState(s, now + 800);
        Check(m.ModeLabel() == MenuLabels::kModeClient, "mode line client");
        s.mode = EmbervaleLoot::kModeHost;
        m.ReadState(s, now + 800);
        Check(m.ModeLabel() == MenuLabels::kModeHost, "mode line host");
        Check(!m.NeedsRead(now + 850) && m.NeedsRead(now + 900), "state read at most every 100 ms");

        // Closing.
        key(VK_ESCAPE, now);
        Check(!m.IsOpen() && m.KeyMode(true) == Mode::Closed, "Esc closes");
        key(VK_F9, now);
        key(VK_F9, now);
        Check(!m.IsOpen(), "F9 closes again");
        Check(m.Selected() == 3, "selection kept across openings");
        const LONG requests = s.toggleRequests[3];
        key(VK_SPACE, now);
        Check(s.toggleRequests[3] == requests, "Space while closed sends nothing");
    }

    void TestSearch()
    {
        std::printf("pages and search field\n");
        MenuState s;
        InitState(s);
        LootMenu::MenuCore m;
        const auto type = [&](const char* keys) {
            for (; *keys != 0; ++keys)
                m.HandleKey(static_cast<std::uint32_t>(*keys), VK_F9, 1000, true, s);
        };
        m.HandleKey(VK_F9, VK_F9, 1000, true, s);
        type("ABC");
        Check(m.Exclusions().Search().empty() && m.KeyMode(true) == Mode::Menu, "page 'Schalter': letters are no text");
        m.HandleKey(VK_TAB, VK_F9, 1000, true, s);
        Check(m.CurrentPage() == LootMenu::Page::Exclusions && m.KeyMode(true) == Mode::Search, "Tab: page 'Ausschluesse' with the search field");
        type(" ERZ 2");
        Check(m.Exclusions().Search() == "erz 2", "letters, digits and space are text, no space in front");
        m.HandleKey(VK_BACK, VK_F9, 1000, true, s);
        Check(m.Exclusions().Search() == "erz ", "Backspace removes one character");
        // Every key that is not text leaves the text alone, also if it reached the menu.
        bool only = true;
        for (std::uint32_t vk = 1; vk < 256; ++vk)
        {
            LootMenu::MenuCore copy = m;
            copy.HandleKey(vk, VK_F9, 1000, true, s);
            only &= AllowedAsText(vk) ? copy.Exclusions().Search().size() == m.Exclusions().Search().size() + 1 : vk == VK_BACK || copy.Exclusions().Search() == m.Exclusions().Search();
        }
        Check(only, "of all 256 keys only letters, digits and space add text");
        Check(s.toggleRequests[0] + s.toggleRequests[1] + s.toggleRequests[2] + s.toggleRequests[3] == 0, "the search field toggles no row");
        type("ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH");
        Check(m.Exclusions().Search().size() == LootMenu::kMaxSearchChars, "at most 24 characters");
        m.HandleKey(VK_TAB, VK_F9, 1000, true, s);
        Check(m.CurrentPage() == LootMenu::Page::Switches && m.KeyMode(true) == Mode::Menu && m.Exclusions().Search().size() == 24, "Tab goes back, the text stays");
        m.HandleKey(VK_TAB, VK_F9, 1000, true, s);
        m.HandleKey(VK_F9, VK_F9, 1000, true, s);
        Check(!m.IsOpen() && m.KeyMode(true) == Mode::Closed, "F9 closes from the search field");
        m.HandleKey(VK_F9, VK_F9, 1000, true, s);
        Check(m.CurrentPage() == LootMenu::Page::Switches && m.Exclusions().Search().empty(), "a new opening starts on 'Schalter' with an empty field");

        // A menu key that the page "Ausschluesse" needs itself.
        for (const std::uint32_t openVk : { VK_BACK, VK_DELETE, VK_PRIOR, VK_NEXT })
        {
            const std::string name = "menu key " + LootConfig::KeyConfigName(openVk);
            LootMenu::MenuCore other;
            const auto press = [&](std::uint32_t vk) { other.HandleKey(vk, openVk, 1000, true, s); };
            press(openVk);
            press(VK_TAB);
            press('A');
            press('B');
            press(openVk);
            Check(other.IsOpen() && other.Exclusions().Search() == (openVk == VK_BACK ? "a" : "ab"), name + ": does the page's work on 'Ausschluesse'");
            press(VK_ESCAPE);
            Check(!other.IsOpen(), name + ": Esc closes there");
            press(openVk);
            press(openVk);
            Check(!other.IsOpen(), name + ": closes on 'Schalter'");
            Check(MenuLabels::LabelText(MenuLabels::kFooterClose, openVk) == L"Esc Schlie\u00DFen", name + ": the footer names Esc");
        }
        Check(MenuLabels::LabelText(MenuLabels::kFooterClose, VK_F9) == L"F9 Schlie\u00DFen", "any other menu key stands in the footer");
    }

    // ------------------------------------------------------------------ page "Ausschluesse"

    // Three names, one of them on two items, and an item without a German name.
    LootMenu::ExclusionView PageView(std::initializer_list<std::uint32_t> excluded)
    {
        LootMenu::ExclusionView view;
        view.state = LootConfig::ListState::Valid;
        view.names = LootCatalog::LoadState::Ready;
        const std::vector<LootCatalog::GameItem> items = { { 0x10, 5, "\xC3\x9C" "bles Buch", "Bad Book", "Book_A" }, { 0x20, 5, "Buch", "Book", "Book_B" },
            { 0x30, 5, "Buch", "Tome", "Book_C" }, { 0x40, 5, "", "Axe", "Tool_Axe" } };
        view.catalog = std::make_shared<LootCatalog::ItemCatalog>(items);
        for (const std::uint32_t id : excluded)
            view.excluded.push_back({ id, "Notiz" });
        return view;
    }

    std::wstring TextOf(const LootMenu::ExclusionPage& page, std::uint32_t now = 1000)
    {
        std::wstring text;
        for (std::size_t i = 0; i < page.Rows().size(); ++i)
            text += (i == page.Selected() ? L">" : L"") + page.TitleOf(page.Rows()[i], now) + (page.Rows()[i].excluded ? L"*" : L"") + L"|";
        return text;
    }

    void TestExclusionPage()
    {
        std::printf("page 'Ausschluesse'\n");
        using LootConfig::ChangeResult;
        using Kind = LootConfig::ListChange::Kind;
        using LootConfig::ListState;
        LootMenu::ExclusionPage page;
        const auto key = [&](std::uint32_t vk, std::uint32_t now = 1000) { page.HandleKey(vk, now); };
        const auto type = [&](const char* keys) { for (; *keys != 0; ++keys) key(static_cast<std::uint32_t>(*keys)); };
        const auto wish = [&](Kind kind, std::vector<std::uint32_t> ids) {
            const std::vector<LootConfig::ListChange> changes = page.TakeChanges();
            if (changes.size() != 1 || changes[0].kind != kind || changes[0].items.size() != ids.size())
                return false;
            for (std::size_t i = 0; i < ids.size(); ++i)
                if (changes[0].items[i].id != ids[i])
                    return false;
            return true;
        };
        bool warning = false;

        page.SetView(PageView({}));
        page.Enter();
        Check(TextOf(page) == L"Ausgeschlossen|Nichts. Zum Hinzuf\u00FCgen oben einen Namen tippen.|", "empty list: a hint, nothing to select, no reset");
        for (std::uint32_t vk = 1; vk < 256; ++vk)
            if (!AllowedAsText(vk))
                key(vk);
        Check(page.TakeChanges().empty() && page.StatusLine(0, 1000, warning) == L"0 Gegenst\u00E4nde ausgeschlossen" && !warning, "no key does anything");

        // Rows and their order; ids nobody knows come last.
        page.SetView(PageView({ 0x99, 0x30, 0x40, 0x10 }));
        Check(TextOf(page) == L"Ausgeschlossen|>Axe*|Buch*|\u00DC" L"bles Buch*|Unbekannter Gegenstand 0x00000099*|Liste zur\u00FCcksetzen \u2026|", "the list by name, unknown ids last, reset");
        Check(page.StatusLine(0, 1000, warning) == L"4 Gegenst\u00E4nde ausgeschlossen" && page.StatusLine(1, 1000, warning) == L"4 Gegenst\u00E4nde ausgeschlossen \u00B7 1 Fund liegen gelassen",
            "count, and what was left behind");
        Check(page.DetailOf(page.Rows()[1]).empty() && page.DetailOf(page.Rows()[2]) == L"Book_C", "the internal name stands next to a name that is not unique");
        Check(page.InfoLine(0) == L"0x00000040 \u00B7 Tool_Axe" && page.InfoLine(1).empty(), "number and internal name of the selected row");

        // Keys on the list.
        key(VK_DOWN);
        Check(page.InfoLine(1).find(L"alle 2 mit diesem Namen") != std::wstring::npos, "hint: all with this name");
        key(VK_RETURN);
        Check(wish(Kind::Remove, { 0x30 }), "Enter on an excluded item: allow it");
        key(VK_NUMPAD5);
        Check(wish(Kind::Remove, { 0x30 }), "Num 5 does the same");
        key(VK_DELETE);
        Check(wish(Kind::Remove, { 0x30 }), "Delete too");
        key(VK_RIGHT);
        const std::vector<LootConfig::ListChange> both = page.TakeChanges();
        Check(both.size() == 1 && both[0].kind == Kind::Add && both[0].items.size() == 2 && both[0].items[0].id == 0x20 && both[0].items[1].id == 0x30 && both[0].items[0].name == "Buch",
            "right: every item with this name, with the name as memo");
        key(VK_LEFT);
        Check(wish(Kind::Remove, { 0x20, 0x30 }), "left: allow every item with this name");
        key(VK_UP);
        key(VK_RIGHT);
        Check(page.TakeChanges().empty(), "a unique name: right does nothing");
        page.SetView(PageView({ 0x99, 0x30, 0x10 }));
        Check(TextOf(page).find(L">Buch*") != std::wstring::npos, "the selected item disappears: the next one is selected");
        page.SetView(PageView({ 0x99, 0x20, 0x30, 0x10 }));
        Check(page.Rows()[page.Selected()].id == 0x30, "the selection stays on its item when another one comes in front");
        key(VK_DOWN);
        key(VK_DOWN);
        Check(page.InfoLine(0) == L"Notiz in der Liste: Notiz", "an unknown id shows the memo");

        // Reset needs a second press.
        key(VK_DOWN);
        key(VK_RETURN, 2000);
        Check(page.TakeChanges().empty() && page.ConfirmsReset(2100) && TextOf(page, 2100).find(L">Wirklich alles erlauben? Noch einmal Enter.") != std::wstring::npos, "first press only asks");
        key(VK_UP, 2200);
        key(VK_DOWN, 2300);
        key(VK_RETURN, 2400);
        Check(page.TakeChanges().empty() && page.ConfirmsReset(2500), "another key in between: it asks again");
        key(VK_RETURN, 2400 + LootMenu::ExclusionPage::kConfirmMs);
        Check(page.TakeChanges().empty(), "too late: it asks again");
        key(VK_RETURN, 2500 + LootMenu::ExclusionPage::kConfirmMs);
        Check(wish(Kind::Reset, {}) && !page.ConfirmsReset(2600 + LootMenu::ExclusionPage::kConfirmMs), "second press: reset");

        // Search.
        page.SetView(PageView({ 0x99, 0x30 }));
        page.Enter();
        type("BUCH");
        Check(TextOf(page) == L">Buch|Buch*|\u00DC" L"bles Buch|" && page.StatusLine(3, 1000, warning) == L"2 Gegenst\u00E4nde ausgeschlossen \u00B7 3 Treffer", "search: all hits, excluded ones marked");
        key(VK_RETURN);
        Check(wish(Kind::Add, { 0x20 }), "Enter on a hit: exclude it");
        key(VK_DELETE);
        Check(page.TakeChanges().empty(), "Delete on an allowed item does nothing");
        type(" UBL");
        Check(TextOf(page) == L">\u00DC" L"bles Buch|", "two words, umlaut as one letter");
        page.Enter();
        type("UEBLES");
        Check(TextOf(page) == L">\u00DC" L"bles Buch|", "umlaut as two letters");
        page.Enter();
        type("TOME");
        Check(TextOf(page) == L">Buch*|", "English name");
        page.Enter();
        type("0X00000099");
        Check(TextOf(page) == L">Unbekannter Gegenstand 0x00000099*|", "an unknown id by its number");
        type("Z");
        Check(TextOf(page) == L"Kein Gegenstand gefunden.|" && page.Selected() == page.Rows().size(), "no hit");

        // The names in another language: the same items are excluded.
        LootMenu::ExclusionView english = PageView({ 0x30, 0x10 });
        std::vector<LootCatalog::GameItem> items = { { 0x10, 5, "", "Bad Book", "Book_A" }, { 0x20, 5, "", "Book", "Book_B" }, { 0x30, 5, "", "Tome", "Book_C" } };
        english.catalog = std::make_shared<LootCatalog::ItemCatalog>(items);
        page.SetView(english);
        page.Enter();
        Check(TextOf(page) == L"Ausgeschlossen|>Bad Book*|Tome*|Liste zur\u00FCcksetzen \u2026|", "names in another language: the same items");

        // Without names.
        LootMenu::ExclusionView nameless = PageView({ 0x30 });
        nameless.catalog = nullptr;
        nameless.names = LootCatalog::LoadState::Loading;
        page.SetView(nameless);
        page.Enter();
        Check(TextOf(page) == L"Ausgeschlossen|>Unbekannter Gegenstand 0x00000030*|Liste zur\u00FCcksetzen \u2026|", "names not read yet: numbers");
        type("X9");
        Check(TextOf(page).find(L"werden noch gelesen") != std::wstring::npos, "search says why there is nothing");
        nameless.names = LootCatalog::LoadState::Failed;
        page.SetView(nameless);
        Check(TextOf(page).find(L"nicht verf\u00FCgbar") != std::wstring::npos, "and when the names cannot be read");

        // "Zuletzt gesehen" stands still while the menu is open.
        page.SetView(PageView({ 0x30 }));
        page.SetSeen({ 0x20, 0x30, 0x77 });
        page.Enter();
        Check(TextOf(page) == L"Zuletzt gesehen|>Buch|Buch*|Unbekannter Gegenstand 0x00000077|Ausgeschlossen|Buch*|Liste zur\u00FCcksetzen \u2026|", "'Zuletzt gesehen' first, excluded ones marked");
        page.SetSeen({ 0x40, 0x20 });
        page.SetView(PageView({ 0x30, 0x20 }));
        Check(TextOf(page).find(L"Zuletzt gesehen|>Buch*|Buch*|Unbekannter") == 0, "new sightings wait for the next opening, marks are updated at once");
        key(VK_RETURN);
        Check(wish(Kind::Remove, { 0x20 }), "Enter works there too");
        page.Enter();
        Check(TextOf(page).find(L"Zuletzt gesehen|>Axe|Buch*|Ausgeschlossen|") == 0, "next opening: the new ones");

        // States of the file and results.
        LootMenu::ExclusionView broken = PageView({});
        broken.state = ListState::Paused;
        page.SetSeen({});
        page.SetView(broken);
        page.Enter();
        Check(TextOf(page) == L"Die Liste ist besch\u00E4digt. Automatisches Sammeln ist pausiert.|>Neue leere Liste anlegen \u2026|", "paused: said, with the way out");
        key(VK_RETURN);
        key(VK_RETURN);
        Check(wish(Kind::Reset, {}), "which also needs two presses");
        broken = PageView({ 0x30 });
        broken.state = ListState::ReadOnly;
        page.SetView(broken);
        Check(TextOf(page).find(L"neueren Version") != std::wstring::npos && TextOf(page).find(L"zur\u00FCcksetzen") == std::wstring::npos, "newer version: no reset");
        broken.state = ListState::FromBackup;
        page.SetView(broken);
        Check(TextOf(page).find(L"letzte gute Kopie") != std::wstring::npos, "copy in use: said");
        for (const ChangeResult result : { ChangeResult::Busy, ChangeResult::TooMany, ChangeResult::Damaged, ChangeResult::NewerVersion, ChangeResult::NotSaved })
        {
            page.SetResult(result, 5000);
            const std::wstring text = page.StatusLine(0, 5100, warning);
            Check(warning && !text.empty() && page.StatusLine(0, 5000 + LootMenu::ExclusionPage::kNoticeMs, warning) != text && !warning, "result " + std::to_string(static_cast<int>(result)) + " is shown for a while");
        }

        // A long list scrolls, and the selection is always in view.
        LootMenu::ExclusionView longer = PageView({});
        for (std::uint32_t id = 1; id <= 300; ++id)
            longer.excluded.push_back({ id * 7, "" });
        page.SetView(longer);
        page.Enter();
        bool visible = true;
        for (const std::uint32_t vk : { VK_NEXT, VK_NEXT, VK_DOWN, VK_PRIOR, VK_UP, VK_PRIOR, VK_PRIOR, VK_UP, VK_UP, VK_DOWN, VK_DOWN, VK_DOWN })
        {
            key(vk);
            visible &= page.Selected() >= page.FirstVisible() && page.Selected() < page.FirstVisible() + LootMenu::ExclusionPage::kVisibleRows;
        }
        Check(visible, "the selected row is always visible");
        page.Enter();
        key(VK_UP);
        Check(page.Rows()[page.Selected()].kind == LootMenu::RowKind::Reset && page.FirstVisible() + LootMenu::ExclusionPage::kVisibleRows == page.Rows().size(), "up from the first item: reset, at the end");
        key(VK_DOWN);
        Check(page.FirstVisible() == 0 && page.Selected() == 1, "and back, with the heading in view");
    }

    // The collecting side on a second thread answers every toggle in the documented order (masks, then
    // acks, then stateSeq) while the menu reads as fast as it can. Once the ack arrives the row must
    // show the new state, never the old one for a frame. acksFirst is the wrong order, for comparison.
    int ToggleStress(int presses, bool acksFirst)
    {
        static MenuState s;
        const std::uint32_t now = 90000;
        InitState(s);
        s.enabledMask = 0;
        LootMenu::MenuCore m;
        m.Open(now);
        m.ReadState(s, now);
        std::atomic<bool> stop{ false };
        std::thread worker([&] {
            LONG acked = 0, enabled = 0;
            while (!stop.load(std::memory_order_relaxed))
            {
                const LONG request = s.toggleRequests[0];
                if (request == acked)
                {
                    YieldProcessor();
                    continue;
                }
                enabled ^= (request - acked) & 1;
                acked = request;
                if (acksFirst)
                {
                    InterlockedExchange(&s.ackedRequests[0], acked);
                    for (int spin = 0; spin < 64; ++spin)
                        YieldProcessor();
                }
                InterlockedExchange(&s.enabledMask, enabled);
                InterlockedExchange(&s.ackedRequests[0], acked);
                InterlockedIncrement(&s.stateSeq);
            }
        });
        int wrong = 0;
        for (int i = 0; i < presses; ++i)
        {
            const bool intended = !m.Row(0, now).on;
            m.Toggle(0, now, s);
            for (;;)
            {
                m.ReadState(s, now);
                const LootMenu::RowView v = m.Row(0, now);
                if (v.on != intended)
                {
                    ++wrong;
                    break;
                }
                if (!v.pending)
                    break;
            }
            while ((s.enabledMask & 1) != (intended ? 1 : 0))
                YieldProcessor();
            m.ReadState(s, now);
        }
        stop.store(true);
        worker.join();
        return wrong;
    }

    void TestToggleStress()
    {
        std::printf("toggle publish order\n");
        Check(ToggleStress(20000, false) == 0, "masks before acks: the row never shows the old state after the ack (20000 presses)");
        std::printf("  info: acks-before-masks order showed the old state on %d of 2000 presses\n", ToggleStress(2000, true));
    }

    // ------------------------------------------------------------------ layout and labels

    void CheckFrame(const LootMenu::MenuCore& core, const LootMenu::MenuViewport& vp, const char* what, std::uint32_t minText)
    {
        using namespace LootMenu;
        MenuFrame frame;
        Check(BuildFrame(core, vp, frame) && !frame.truncated && frame.labelVersion == 7, std::string(what) + ": fits into the sprite limit");
        Check(frame.textSprites >= minText, std::string(what) + ": texts are there");
        bool inside = true, pixelExact = true;
        for (std::uint32_t i = 1; i < frame.count; ++i)  // 0 is the panel itself
        {
            const MenuSprite& sp = frame.sprites[i];
            const float left = sp.rect[0] - sp.rect[2], top = sp.rect[1] - sp.rect[3];
            inside &= left >= frame.panelX0 - 2.0f && sp.rect[0] + sp.rect[2] <= frame.panelX1 + 2.0f && top >= frame.panelY0 - 2.0f &&
                sp.rect[1] + sp.rect[3] <= frame.panelY1 + 2.0f;
            if (sp.text)
                pixelExact &= std::fabs(left - std::floor(left + 0.5f)) < 1e-3f && std::fabs(top - std::floor(top + 0.5f)) < 1e-3f;
        }
        Check(inside, std::string(what) + ": every sprite lies inside the panel");
        Check(pixelExact, std::string(what) + ": text strips sit on whole pixels");
    }

    void TestLayout()
    {
        std::printf("layout\n");
        using namespace LootMenu;
        using LootConfig::MenuPosition;
        MenuViewport vp;
        vp.width = 1920;
        vp.height = 1080;
        float s = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        PanelPlacement(vp, Page::Switches, s, x0, y0, x1, y1);
        Check(std::fabs(s - 1.0f) < 1e-6f && x1 - x0 == 560.0f && y1 - y0 == 330.0f, "1080p: 560 x 330");
        Check(x0 == 32.0f && y0 == 375.0f, "default: left, 32 px margin, vertically centred");
        const struct { MenuPosition position; float x, y; } places[] = { { MenuPosition::LeftTop, 32.0f, 32.0f }, { MenuPosition::LeftBottom, 32.0f, 718.0f },
            { MenuPosition::Center, 680.0f, 375.0f }, { MenuPosition::RightCenter, 1328.0f, 375.0f } };
        for (const auto& place : places)
        {
            vp.position = place.position;
            PanelPlacement(vp, Page::Switches, s, x0, y0, x1, y1);
            Check(x0 == place.x && y0 == place.y, "position " + std::to_string(static_cast<int>(place.position)));
        }
        vp.width = 2560;
        vp.height = 1440;
        PanelPlacement(vp, Page::Switches, s, x0, y0, x1, y1);
        Check(x1 - x0 == 747.0f && y1 - y0 == 440.0f, "1440p: 747 x 440");
        vp.width = 3840;
        vp.height = 2160;
        PanelPlacement(vp, Page::Switches, s, x0, y0, x1, y1);
        Check(x1 - x0 == 1120.0f && y1 - y0 == 660.0f, "2160p: 1120 x 660");
        vp.width = 640;
        vp.height = 360;
        PanelPlacement(vp, Page::Switches, s, x0, y0, x1, y1);
        Check(x0 >= 0.0f && y0 >= 0.0f && x1 <= 640.0f && y1 <= 360.0f, "tiny window: panel shrinks to fit");
        PanelPlacement(vp, Page::Exclusions, s, x0, y0, x1, y1);
        Check(x0 >= 0.0f && y0 >= 0.0f && x1 <= 640.0f && y1 <= 360.0f, "tiny window: the taller page too");

        MenuState state;
        const std::uint32_t now = 10000;
        InitState(state);
        MenuCore core;
        core.ReadState(state, now);
        core.Open(now);
        MenuFrame frame;
        vp = MenuViewport{};
        vp.width = 1920;
        vp.height = 1080;
        vp.nowMs = now;
        Check(BuildFrame(core, vp, frame) && !frame.truncated && frame.textSprites == 0, "no labels: panel and pills only");
        std::string error;
        std::shared_ptr<MenuLabels::LabelSet> labels = MenuLabels::Bake(1080, VK_F9, &error);
        if (!Check(labels != nullptr, "labels baked for the layout test"))
            return;
        labels->version = 7;
        vp.labels = labels.get();
        CheckFrame(core, vp, "switches", 1 + 1 + 2 + 4 * 3 + 4);    // title, mode, tabs, rows, footer
        // On a server the switches do not count, but nothing is wrong: no warning colour, unlike the other hints.
        state.reasons = 0;
        state.availableMask = 0xF;
        const auto textColors = [&] {
            std::vector<std::vector<float>> colors;
            core.ReadState(state, now);
            BuildFrame(core, vp, frame);
            for (std::uint32_t i = 0; i < frame.count; ++i)
                if (frame.sprites[i].text)
                    colors.emplace_back(frame.sprites[i].color, frame.sprites[i].color + 3);
            std::sort(colors.begin(), colors.end());
            colors.erase(std::unique(colors.begin(), colors.end()), colors.end());
            return colors;
        };
        const auto plain = textColors();
        const std::uint32_t plainTexts = frame.textSprites;
        const auto pills = [&] {                          // how strongly the four switches are drawn
            std::vector<float> alphas;
            for (std::uint32_t i = 0; i < frame.count; ++i)
                if (frame.sprites[i].mode == kModePill)
                    alphas.push_back(frame.sprites[i].color[3]);
            return alphas;
        };
        Check(pills() == std::vector<float>(4, 1.0f), "in the own world: four full switches");
        state.mode = EmbervaleLoot::kModeClient;
        state.reasons = EmbervaleLoot::kReasonClient * 0x1111;
        Check(textColors() == plain, "on a server: the colours of a normal menu");
        CheckFrame(core, vp, "on a server", 20);
        Check(pills() == std::vector<float>(4, 0.45f) && frame.textSprites == plainTexts, "on a server: pale switches, every row keeps its texts");
        const auto strips = [&](std::uint16_t id) {       // how often a label is drawn, and in which red
            const MenuLabels::LabelRect& r = labels->rects[id];
            std::vector<float> reds;
            for (std::uint32_t i = 0; i < frame.count; ++i)
                if (frame.sprites[i].text && frame.sprites[i].uv[0] == r.x / static_cast<float>(labels->atlasWidth) &&
                    frame.sprites[i].uv[1] == r.y / static_cast<float>(labels->atlasHeight))
                    reds.push_back(frame.sprites[i].color[0]);
            return reds;
        };
        const std::vector<float> ink = strips(MenuLabels::kTitle);
        Check(ink.size() == 1 && strips(MenuLabels::kModeClient) == ink, "on a server: the line at the top, once, as dark as the title");
        MenuCore old;                                     // together with an old Minimap Plus
        old.SetUpdateNotice();
        old.ReadState(state, now);
        old.Open(now);
        BuildFrame(old, vp, frame);
        Check(strips(MenuLabels::kModeClient) == ink && strips(MenuLabels::kNoticeUpdateMinimap).empty(), "on a server: the line goes before the update notice");
        state.reasons = EmbervaleLoot::kReasonWaiting * 0x1111;
        Check(textColors().size() == plain.size() + 1, "any other hint: the warning colour");
        core.SetUpdateNotice();
        CheckFrame(core, vp, "with the update notice", 20);
        core.SetInputKind(InputKind::Fallback);
        CheckFrame(core, vp, "polled keys", 17);                    // no tabs, Numpad footer
        core.SetInputKind(InputKind::Subclass);
        core.HandleKey(VK_TAB, VK_F9, now, true, state);
        PanelPlacement(vp, Page::Exclusions, s, x0, y0, x1, y1);
        Check(x1 - x0 == 560.0f && y1 - y0 == 488.0f && x0 == 32.0f && y0 == 296.0f, "page 'Ausschluesse' at 1080p: 560 x 488");
        CheckFrame(core, vp, "exclusions, empty", 60);
        for (std::size_t i = 0; i < kMaxSearchChars; ++i)
            core.HandleKey('W', VK_F9, now, true, state);           // the widest letter
        CheckFrame(core, vp, "exclusions, full search field", 60 + 24);

        // The worst case: long names, all twice, all excluded, a full view.
        std::vector<LootCatalog::GameItem> items;
        ExclusionView view;
        view.state = LootConfig::ListState::Valid;
        view.names = LootCatalog::LoadState::Ready;
        for (std::uint32_t id = 1; id <= 1000; ++id)
        {
            const std::string number = std::to_string(id / 2);
            items.push_back({ id, 1, "illi li ili ill iil ili li ilil ili " + number, "", "il_il_illi_lili_lil_iili_lil_il_il_iilil_ilili_il_il_" + number });
            view.excluded.push_back({ id, "" });
        }
        view.catalog = std::make_shared<LootCatalog::ItemCatalog>(items);
        core.Exclusions().SetView(view);
        core.Exclusions().Enter();
        for (const std::uint32_t skipped : { 0u, 99999u })
        {
            state.skippedSources = static_cast<LONG>(skipped);
            core.ReadState(state, now);
            CheckFrame(core, vp, "exclusions, full list", 400);
        }
        BuildFrame(core, vp, frame);
        std::printf("  info: %u of %u sprites with a full list\n", frame.count, kMaxMenuSprites);
        core.HandleKey(VK_UP, VK_F9, now, true, state);
        CheckFrame(core, vp, "exclusions, end of the list", 400);
        vp.width = 0;
        Check(!BuildFrame(core, vp, frame), "no viewport: nothing");
    }

    bool AllowedChar(wchar_t ch)
    {
        return ch < 128 || ch == 0xE4 || ch == 0xF6 || ch == 0xFC || ch == 0xC4 || ch == 0xD6 || ch == 0xDC || ch == 0xDF || ch == 0x2013 || ch == 0x2026;
    }

    void TestLabels()
    {
        std::printf("labels\n");
        using namespace MenuLabels;
        // Exact German text (code points, independent of the source encoding).
        const std::wstring loot = LabelText(kRowLabel2, VK_F9);
        Check(loot.size() == 27 && loot[21] == 0xFC, "row 3 label: 'Gegner automatisch pl\\u00FCndern'");
        const std::wstring close = LabelText(kFooterClose, VK_F9);
        Check(close.size() == 12 && close.substr(0, 3) == L"F9 " && close[9] == 0xDF, "footer: 'F9 Schlie\\u00DFen'");
        Check(LabelText(kFooterClose, VK_F6).substr(0, 3) == L"F6 ", "footer names the configured key");
        Check(LabelText(kStateUnsafe, VK_F9).find(static_cast<wchar_t>(0x2013)) != std::wstring::npos, "en dash in 'Nicht sicher - deaktiviert'");
        Check(LabelText(kRowSub0, VK_F9).back() == 0x2026, "ellipsis after 'Steine'");
        Check(LabelText(kTitle, VK_F9) == L"Automatisch sammeln", "title");
        Check(LabelText(kStateListPaused, VK_F9) == L"Ausschlussliste besch\u00E4digt - Sammeln pausiert" &&
            LabelText(kNoticeUpdateMinimap, VK_F9) == L"Bitte Minimap Plus aktualisieren" && LabelText(kTabExclusions, VK_F9) == L"Ausschl\u00FCsse",
            "texts fixed by the contract");
        // Single characters: every one the label table names is found again, blanks and strangers are not.
        std::uint32_t glyphs = 0;
        bool roundTrip = true;
        for (std::uint32_t ch = 0; ch < 0x10000; ++ch)
            if (const std::uint16_t id = GlyphLabel(static_cast<wchar_t>(ch)); id != kNoLabel)
            {
                ++glyphs;
                roundTrip &= id >= kFirstGlyph && id < kLabelCount && LabelText(static_cast<LabelId>(id), 0) == std::wstring(1, static_cast<wchar_t>(ch));
            }
        Check(roundTrip && glyphs == static_cast<std::uint32_t>(kLabelCount - kFirstGlyph), "characters: " + std::to_string(glyphs));
        Check(GlyphLabel(L' ') == kNoLabel && GlyphLabel(0xA0) == kNoLabel && GlyphLabel(0xAD) == kNoLabel && GlyphLabel(0x4E2D) == kNoLabel && GlyphLabel(0) == kNoLabel &&
            GlyphLabel(0xDF) != kNoLabel && GlyphLabel(0x201E) != kNoLabel, "umlauts and quotation marks are there, blanks are not");
        bool clean = true, nonEmpty = true;
        for (std::uint16_t id = 0; id < kFirstGlyph; ++id)
        {
            const std::wstring t = LabelText(static_cast<LabelId>(id), VK_F9);
            nonEmpty &= !t.empty();
            for (wchar_t ch : t)
                clean &= AllowedChar(ch);
        }
        Check(nonEmpty && clean, "every label non-empty, only ASCII/umlauts/sharp s/dash/ellipsis (no mojibake)");
        Check(KeyDisplayName(VK_F9) == L"F9" && KeyDisplayName(VK_F24) == L"F24" && KeyDisplayName(VK_INSERT) == L"Einfg", "key display names");

        std::string error;
        std::shared_ptr<LabelSet> sets[] = { Bake(1080, VK_F9, &error), Bake(1440, VK_F9, &error), Bake(2160, VK_F9, &error), Bake(3240, VK_F9, &error) };
        if (!Check(sets[0] && sets[1] && sets[2] && sets[3], "bake at 1080p, 1440p, 2160p and the largest scale: " + error))
            return;
        std::printf("  face %ls, %.1f / %.1f / %.1f ms, atlas rows %u / %u / %u / %u\n", sets[0]->face, sets[0]->bakeMs, sets[1]->bakeMs, sets[2]->bakeMs,
            sets[0]->usedHeight, sets[1]->usedHeight, sets[2]->usedHeight, sets[3]->usedHeight);
        for (const auto& set : sets)
        {
            bool ok = true;
            for (std::uint16_t id = 0; id < kLabelCount; ++id)
            {
                const LabelRect& r = set->rects[id];
                ok &= r.present && r.glyphsOk && r.inkRight >= r.inkLeft && r.advance > 0 && static_cast<std::uint32_t>(r.x + r.w) <= kAtlasWidth &&
                    static_cast<std::uint32_t>(r.y + r.h) <= set->usedHeight;
                std::uint32_t sum = 0;
                for (std::uint32_t y = r.y; y < static_cast<std::uint32_t>(r.y + r.h); ++y)
                    for (std::uint32_t x = r.x; x < static_cast<std::uint32_t>(r.x + r.w); ++x)
                        sum += set->alpha[static_cast<std::size_t>(y) * kAtlasWidth + x];
                ok &= sum > (id < kFirstGlyph ? 255u * 4u : 255u);   // a full stop is small
            }
            Check(ok, "every strip rasterised with full glyph coverage and ink");
            Check(set->missingGlyphLabels == 0, "no missing glyphs");
            Check(set->alpha.size() == static_cast<std::size_t>(kAtlasWidth) * set->usedHeight && set->usedHeight <= kAtlasHeight, "atlas size");

            // Widths in 1080p units: a row's second line starts at 26 and must end before the widest
            // state text; mode line and notice fit between the panel margins; title and tabs do not meet.
            const auto width = [&](std::uint16_t id) { return (set->rects[id].inkRight + 1 - set->rects[id].inkLeft) / set->scale; };
            const float stateLeft = 560.0f - 20.0f - 44.0f - 10.0f - width(kStateIncluded);
            bool fits = 22.0f + width(kTitle) + 16.0f <= 560.0f - 22.0f - width(kTabExclusions) - 16.0f - width(kTabSwitches);
            float widest = 0.0f;
            for (std::uint16_t id : { kStateStarting, kStateConflict, kStateNoPlayer, kStateWaiting, kStateRestart, kStateUnsafe, kStateError,
                     kStateListPaused, kRowSub0, kRowSub1, kRowSub2, kRowSub3 })
            {
                widest = (std::max)(widest, width(id));
                fits &= 26.0f + width(id) + 8.0f <= stateLeft;
            }
            for (std::uint16_t id : { kModeSolo, kModeHost, kModeClient, kModeUnknown, kNoticeUpdateMinimap })
                fits &= 22.0f + width(id) <= 560.0f - 22.0f;
            for (std::uint16_t enter : { kFooterExclude, kFooterAllow, kFooterReset })
                fits &= width(kFooterClose) + 24.0f + width(kFooterSelect) + width(enter) + width(kFooterTabSwitches) + 3 * 10.0f <= 560.0f - 44.0f;
            Check(fits, "every hint, reason, mode line, tab and footer of the list fits the panel");
            std::printf("  info: widest second line %.0f of %.0f\n", widest, stateLeft - 34.0f);
        }
        bool monotonic = true;
        for (std::uint16_t id = 0; id < kLabelCount; ++id)
            monotonic &= sets[0]->rects[id].w < sets[2]->rects[id].w && sets[0]->rects[id].h < sets[1]->rects[id].h && sets[1]->rects[id].h < sets[2]->rects[id].h;
        Check(monotonic, "strip sizes grow with the resolution");
        Check(sets[0]->rolePx[kFontTitle] == 26 && sets[0]->rolePx[kFontRow] == 20 && sets[0]->rolePx[kFontSub] == 15 && sets[0]->rolePx[kFontState] == 16 &&
            sets[0]->rolePx[kFontSmall] == 14, "1080p font sizes 26/20/15/16/14");
        Check(sets[1]->rolePx[kFontTitle] == 35 && sets[2]->rolePx[kFontTitle] == 52, "title 35 px at 1440p, 52 px at 2160p");

        // Publishing.
        ResetPublished();
        Check(CurrentVersion() == 0 && Current() == nullptr, "nothing published initially");
        Publish(sets[0]);
        const std::uint32_t v1 = CurrentVersion();
        Publish(sets[1]);
        Check(v1 != 0 && CurrentVersion() == v1 + 1 && Current().get() == sets[1].get(), "publish bumps the version");
        RequestHeight(1440);
        Check(RequestedHeight() == 1440, "requested height stored");
        ResetPublished();
        Check(Current() == nullptr && RequestedHeight() == 0, "reset clears");
        Check(ScaleForHeight(1080) == 1.0f && ScaleForHeight(100) == 0.5f && ScaleForHeight(10000) == 3.0f, "scale clamp");
    }

    // ------------------------------------------------------------------ the instance on a hidden window

    constexpr LootMenu::Environment kPlaying{ true, false, true };

    void TestInstance(HWND window)
    {
        std::printf("instance: window subclass, opening and closing\n");
        using namespace LootMenu;
        MenuState& state = EmbervaleLoot::State();
        InitState(state);
        std::uint32_t now = 1000000;
        LootConfig::MenuConfig config;
        config.menuVk = VK_F9;
        Initialize(&Test::Log, config, now);
        Check(GameInput::Installed(), "the hidden localWindowClass window is subclassed");
        const auto tick = [&](const Environment& environment) { Tick(now += 50, environment); };
        const auto open = [&] {
            Test::Press(window, VK_F9);
            tick(kPlaying);
            return IsOpen();
        };
        tick(kPlaying);
        Check(Test::LogCount("input=subclass key=F9") == 1, "one summary line");

        Check(!Test::Press(window, 'W') && !Test::Press(window, VK_ESCAPE) && !Test::Press(window, VK_TAB), "closed: the game gets its keys");
        Check(Test::Press(window, VK_F9), "F9 does not reach the game");
        tick({ false, false, true });
        Check(!IsOpen(), "not in front: does not open");
        Test::Press(window, VK_F9);
        tick({ true, true, true });
        Check(!IsOpen() && state.gameUiOpen == 1, "pointer visible: does not open, gameUiOpen = 1");
        tick({ false, false, true });
        Check(state.gameUiOpen == 1, "gameUiOpen keeps its value while the game is not in front");
        Test::Press(window, VK_F9);
        state.playerKnown = 0;
        tick(kPlaying);
        Check(!IsOpen() && state.gameUiOpen == 0, "player not known: does not open");
        state.playerKnown = 1;
        Test::Press(window, VK_F9);
        tick({ true, false, false });
        Check(!IsOpen() && !Test::Press(window, VK_SPACE), "nothing can be drawn: does not open, the game keeps its keys");
        Check(Test::LogCount("not opened") == 4, "each reason is logged once");

        Check(open() && state.menuOpen == 1, "in front, no pointer, player known: opens");
        Check(Test::Press(window, VK_UP) && Test::Press(window, VK_TAB) && !Test::Press(window, VK_F7) && !Test::Press(window, VK_F10) && !Test::Press(window, VK_ADD),
            "open: own keys swallowed, F7, F10 and + reach the game");
        tick(kPlaying);
        Check(Test::Press(window, 'E') && !Test::Press(window, VK_OEM_MINUS), "search field: letters swallowed, - is not");
        tick(kPlaying);
        Check(Test::Press(window, VK_ESCAPE), "Esc swallowed");
        Check(!Pump(now) && !IsOpen() && state.menuOpen == 0, "the present thread closes on Esc at once");
        Check(!Test::Press(window, VK_UP) && !Test::Press(window, 'E'), "closed: keys go to the game again");

        Test::Press(window, VK_F9);
        Check(!Pump(now) && !IsOpen(), "the present thread never opens the menu");
        tick(kPlaying);
        Check(IsOpen(), "the worker does, with the same press");
        SendMessageW(window, WM_KILLFOCUS, 0, 0);
        Check(!Pump(now) && !IsOpen(), "WM_KILLFOCUS closes it");
        Check(open(), "open again");
        tick({ false, false, true });
        Check(!IsOpen(), "not in front any more: closed");
        Check(open(), "open again");
        tick({ true, true, true });
        Check(!IsOpen(), "a window of the game with a pointer: closed");
        Check(open(), "open again");
        state.playerKnown = 0;
        tick(kPlaying);
        Check(!IsOpen(), "player lost: closed");
        state.playerKnown = 1;

        Check(open(), "open again");
        for (int i = 0; i < 40; ++i)
        {
            NoteDrawn(now);
            tick(kPlaying);
        }
        Check(IsOpen(), "drawn for two seconds: stays open");
        for (int i = 0; i < 22; ++i)
            tick(kPlaying);
        Check(!IsOpen() && Test::LogCount("nothing was drawn") == 1, "nothing drawn for a second: closed, one line");

        MenuFrame frame;
        MenuViewport vp;
        vp.width = 1920;
        vp.height = 1080;
        Check(!BuildMenuFrame(vp, frame), "closed: no frame");
        config.position = LootConfig::MenuPosition::RightCenter;
        config.menuVk = VK_F6;
        SetOptions(config);
        Check(!Test::Press(window, VK_F9) && Test::Press(window, VK_F6), "the new key works at once, the old one is free");
        tick(kPlaying);
        vp.nowMs = now;
        Check(IsOpen() && BuildMenuFrame(vp, frame) && frame.panelX1 == 1888.0f, "opens with F6 on the right side");
        Shutdown();
        Check(!IsOpen() && state.menuOpen == 0 && GetWindowLongPtrW(window, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&Test::GameProc) &&
            !Test::Press(window, VK_F6), "Shutdown closes the menu, the window has its own procedure back");
    }

    // The menu key can be a key that the game needs in its own windows, for example Backspace.
    void TestKeyOfTheGame(HWND window)
    {
        std::printf("instance: a menu key that the game needs, too\n");
        using namespace LootMenu;
        InitState(EmbervaleLoot::State());
        std::uint32_t now = 1000000;
        LootConfig::MenuConfig config;
        config.menuVk = VK_BACK;
        Initialize(&Test::Log, config, now);
        const auto reaches = [&](const Environment& environment) {
            Tick(now += 50, environment);
            const LPARAM scan = static_cast<LPARAM>(MapVirtualKeyW(VK_BACK, MAPVK_VK_TO_VSC)) << 16;
            Test::g_received.clear();
            SendMessageW(window, WM_KEYDOWN, VK_BACK, scan | 1);
            SendMessageW(window, WM_CHAR, 8, scan | 1);
            SendMessageW(window, WM_KEYUP, VK_BACK, scan | 1 | (1 << 30) | (static_cast<LPARAM>(1) << 31));
            const std::size_t received = Test::g_received.size();
            Tick(now += 50, environment);
            return received;
        };
        Test::g_log.clear();
        Check(reaches({ true, true, true }) == 3 && !IsOpen(), "a window of the game is open: the game gets key, character and release");
        Check(Test::LogCount("not opened: a window of the game is open") == 1, "the log still says why the menu did not open");
        EmbervaleLoot::State().playerKnown = 0;
        Check(reaches(kPlaying) == 3 && !IsOpen(), "main menu (no player): the game gets them");
        EmbervaleLoot::State().playerKnown = 1;
        Check(reaches(kPlaying) == 0 && IsOpen(), "in the world: the menu opens, the game gets nothing");
        Check(reaches(kPlaying) == 0 && !IsOpen(), "and closes");
        Shutdown();
    }

    // The game makes its window anew.
    void TestNewWindow(HWND& window)
    {
        std::printf("instance: the game destroys its window\n");
        using namespace LootMenu;
        InitState(EmbervaleLoot::State());
        std::uint32_t now = 1000000;
        LootConfig::MenuConfig config;
        config.menuVk = VK_F9;
        Initialize(&Test::Log, config, now);
        const auto opens = [&] {
            Tick(now += 50, kPlaying);
            Test::Press(window, VK_F9);
            Tick(now += 50, kPlaying);
            return IsOpen();
        };
        Check(opens(), "opens in the first window");
        Test::g_log.clear();
        DestroyWindow(window);
        Check(!GameInput::Installed() && !Pump(now) && !IsOpen(), "window gone: not installed any more, the menu closes");
        Tick(now += 50, Environment{});
        Check(Test::LogCount("the game closed its window") == 1, "one log line");
        window = Test::CreateHiddenGameWindow();
        for (int i = 0; i < 21; ++i)
            Tick(now += 50, Environment{});              // the search runs once a second
        Check(GameInput::Installed() && Test::LogCount("input=subclass") == 1, "the new window is found, one log line");
        Check(opens(), "opens in the new window");
        Shutdown();
        Check(GetWindowLongPtrW(window, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&Test::GameProc), "Shutdown gives the new window its procedure back");
    }

    LRESULT CALLBACK OtherSubclass(HWND window, UINT message, WPARAM w, LPARAM l);
    WNDPROC g_belowOther = nullptr;
    LRESULT CALLBACK OtherSubclass(HWND window, UINT message, WPARAM w, LPARAM l) { return CallWindowProcW(g_belowOther, window, message, w, l); }

    // ------------------------------------------------------------------ contract 7.4

    void TestOldMinimap(HWND window)
    {
        std::printf("old Minimap Plus (contract 7.4)\n");
        using namespace LootMenu;
        const std::wstring name = L"Local\\EmbervaleLootState-" + std::to_wstring(GetCurrentProcessId());
        const std::uint32_t now = GetTickCount();
        Check(!LegacyMinimap::IsRunning(now), "no block: not running");
        const HANDLE left = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
        Check(left == nullptr, "the check did not create the block");

        const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        LONG* const block = static_cast<LONG*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 4096));
        block[0] = 0x54534C45;
        block[1] = 4;
        block[2] = 256;
        const auto beat = [&](std::uint32_t at) { block[23] = static_cast<LONG>(at); };   // offset 92
        Check(!LegacyMinimap::IsRunning(now), "a block without a heartbeat");
        beat(now - 2900);
        Check(LegacyMinimap::IsRunning(now), "heartbeat 2.9 s old");
        beat(now - 3000);
        Check(!LegacyMinimap::IsRunning(now), "heartbeat 3 s old");
        beat(now + 20);
        Check(LegacyMinimap::IsRunning(now), "heartbeat written just now");
        block[1] = 3;
        Check(!LegacyMinimap::IsRunning(now), "another layout");
        block[1] = 4;
        block[0] = 1;
        Check(!LegacyMinimap::IsRunning(now), "another magic value");
        block[0] = 0x54534C45;

        LONG before[1024];
        std::memcpy(before, block, sizeof(before));
        Test::g_log.clear();
        LootConfig::MenuConfig config;
        config.menuVk = VK_F9;
        Initialize(&Test::Log, config, now);
        Tick(now + 50, kPlaying);
        Test::Press(window, VK_F9);
        Tick(now + 100, kPlaying);
        Check(IsOpen() && Test::LogCount("using F8 in this session") == 1, "first press: the menu opens with the notice, one line");
        Test::Press(window, VK_F8);
        Tick(now + 150, kPlaying);
        Check(!IsOpen() && !Test::Press(window, VK_F9) && Test::Press(window, VK_F8), "from now on F8, and F9 goes to the old minimap");
        Tick(now + 200, kPlaying);
        SetOptions(config);
        Check(IsOpen() && !Test::Press(window, VK_F9), "a changed settings file does not bring F9 back");
        Check(std::memcmp(before, block, sizeof(before)) == 0, "nothing was written into the old block");

        // Someone subclassed after us: our procedure stays in the chain and swallows nothing.
        g_belowOther = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OtherSubclass)));
        Shutdown();
        Check(GetWindowLongPtrW(window, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&OtherSubclass), "a foreign procedure on top is left alone");
        Check(!Test::Press(window, VK_SPACE) && !Test::Press(window, 'A'), "and the game still gets its keys");
        SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_belowOther));
        UnmapViewOfFile(block);
        CloseHandle(mapping);
    }

    // ------------------------------------------------------------------ LootUi

    void TestLootUi(HWND window, const std::wstring& folder)
    {
        std::printf("LootUi\n");
        CreateDirectoryW(folder.c_str(), nullptr);
        const std::wstring menu = folder + L"\\loot_menu.json", list = folder + L"\\loot_exclusions.json";
        const auto clear = [&] {
            for (const std::wstring& file : { menu, list, list + L".bak", list + L".bad", folder + L"\\item_catalog.json" })
                DeleteFileW(file.c_str());
        };
        clear();
        Check(LootUi::CurrentFilter() == nullptr && LootFilter::Check(LootUi::CurrentFilter(), true, 5) == LootFilter::kListPaused, "before Start: no filter = paused");
        LootUi::StartParams params;
        Check(!LootUi::Start(params), "Start without folder and log refuses");
        params.log = &Test::Log;
        params.configDir = params.dataDir = params.gameDir = folder.c_str();   // no game files there
        Check(LootUi::Start(params), "Start");
        const LootFilter::ItemFilter* const empty = LootUi::CurrentFilter();
        Check(empty != nullptr && empty->state == LootFilter::kReady && empty->count == 0, "no list file: ready and empty");
        Check(LootConfig::FileStamp(menu) != 0 && LootConfig::FileStamp(list) == 0, "loot_menu.json written, no list made up");

        Test::g_log.clear();
        LootConfig::WriteFileAtomic(menu, "{\"schema\":1,\"menu_key\":\"F6\"}");
        std::uint32_t now = GetTickCount();
        LootUi::Tick(now += 100);
        Check(Test::LogCount("key=F6") == 0, "the file is looked at once a second");
        LootUi::Tick(now += 1000);
        Check(Test::LogCount("menu | key=F6") == 1, "a changed file is read while running");

        // The launcher changes the list: the hooks see it within a second.
        LootConfig::WriteFileAtomic(list, "{\"schema\":1,\"revision\":1,\"items\":[{\"id\":\"0x00000005\"}]}");
        LootUi::Tick(now += 1000);
        const LootFilter::ItemFilter* const five = LootUi::CurrentFilter();
        Check(five != empty && five->Contains(5) && five->version > empty->version && empty->count == 0, "a new list is a new snapshot, the old one is unchanged");
        LootUi::Tick(now += 1000);
        Check(LootUi::CurrentFilter() == five, "no change, no new snapshot");
        LootConfig::WriteFileAtomic(list, "{\"schema\":1,");
        LootUi::Tick(now += 1000);
        Check(LootUi::CurrentFilter() == five && Test::LogCount("last good copy") == 1, "damaged while running: the list stays");
        DeleteFileW((list + L".bak").c_str());
        LootConfig::WriteFileAtomic(list, "damaged again");
        LootUi::Tick(now += 1000);
        Check(LootFilter::Check(LootUi::CurrentFilter(), true, 1) == LootFilter::kListPaused, "damaged without a copy: paused, never 'empty'");
        LootUi::Stop();
        Check(LootUi::Start(params) && LootFilter::Check(LootUi::CurrentFilter(), true, 1) == LootFilter::kListPaused, "also after a restart");
        LootUi::Stop();

        // From the key to the file and the hooks. LootUi asks Windows whether this process is in front;
        // that is never so here, so the menu is driven directly and LootUi carries out what it wants.
        clear();
        LootUi::Start(params);
        MenuState& state = EmbervaleLoot::State();
        InitState(state);
        now = GetTickCount();
        const auto press = [&](std::uint32_t vk) {
            LootMenu::Tick(now += 50, kPlaying);
            Test::Press(window, vk);
            LootMenu::Pump(now);
        };
        LootEngine::SeenItem seen;
        for (const std::uint32_t id : { 0x11u, 0x22u, 0x33u, 0x22u, 0u })
        {
            seen.itemId = id;
            seen.tickMs = now += 1;
            LootUi::NoteSeen(seen);
        }
        LootUi::Tick(now += 50);
        LootMenu::Tick(now += 50, kPlaying);
        Test::Press(window, VK_F9);
        LootMenu::Tick(now += 50, kPlaying);
        Check(LootMenu::IsOpen(), "menu open");
        press(VK_TAB);
        press(VK_RETURN);                                // the newest sighting is selected: 0x22
        LootUi::Tick(now += 50);
        Check(LootUi::CurrentFilter()->count == 1 && LootUi::CurrentFilter()->Contains(0x22), "Enter: in the next tick the hooks have it");
        std::string text;
        LootConfig::ReadFileBytes(list, text);
        Check(text.find("0x00000022") != std::string::npos && LootConfig::FileStamp(list + L".bak") != 0, "and the file");

        const auto open = [&] {
            for (int i = 0; i < 2; ++i)
                LootMenu::Tick(now += 50, kPlaying);
            Test::Press(window, VK_F9);
            LootMenu::Tick(now += 50, kPlaying);
            press(VK_TAB);
        };
        open();
        {
            const LootConfig::FileLock other(list, 0);
            press(VK_DOWN);
            press(VK_RETURN);
            Test::g_log.clear();
            LootUi::Tick(now += 50);
            LootUi::Tick(now += 200);
            Check(Test::LogCount("refused") == 0 && LootUi::CurrentFilter()->count == 1, "list locked: the change waits");
            LootUi::Tick(now += 400);
            Check(Test::LogCount("refused") == 1 && LootUi::CurrentFilter()->count == 1, "after half a second it is refused, never forced");
        }
        LootUi::Tick(now += 50);
        Check(LootUi::CurrentFilter()->count == 1, "and does not come later");

        // Many threads, more sightings than slots: nothing breaks, the menu gets the newest ones.
        std::vector<std::thread> hooks;
        for (std::uint32_t t = 0; t < 4; ++t)
            hooks.emplace_back([t] {
                LootEngine::SeenItem item;
                for (std::uint32_t i = 1; i <= 20000; ++i)
                {
                    item.itemId = (t + 1) << 16 | i;
                    item.tickMs = i;
                    LootUi::NoteSeen(item);
                }
            });
        for (int i = 0; i < 50; ++i)
            LootUi::Tick(now += 50);
        for (std::thread& hook : hooks)
            hook.join();
        LootUi::Tick(now += 50);
        LootUi::Stop();
        clear();
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2)
        return 2;
    TestKeySets();
    TestKeyFilter();
    TestPollerAndRing();
    TestMenuCore();
    TestSearch();
    TestExclusionPage();
    TestToggleStress();
    TestLayout();
    TestLabels();
    HWND window = Test::CreateHiddenGameWindow();
    if (Check(window != nullptr && !IsWindowVisible(window), "hidden test window"))
    {
        TestInstance(window);
        TestKeyOfTheGame(window);
        TestNewWindow(window);
        TestOldMinimap(window);
        TestLootUi(window, argv[1]);
    }
    return Test::Finish("menu_test");
}
