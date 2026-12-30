#include "menu/loot_menu.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>

#include "config/key_names.h"
#include "menu/legacy_minimap.h"

namespace LootMenu
{
    using namespace EmbervaleLoot;

    // ================================================================== MenuCore

    void MenuCore::Open(std::uint32_t now)
    {
        m_open = true;
        m_page = Page::Switches;
        m_exclusions.Enter();
        // Knobs start where they are: no slide on opening.
        for (int r = 0; r < kRowCount; ++r)
        {
            const float target = DisplayedOn(r, now) ? 1.0f : 0.0f;
            m_knobFrom[r] = m_knobTo[r] = target;
            m_knobStart[r] = now - 10u * kKnobSlideMs;
        }
    }

    void MenuCore::HandleKey(std::uint32_t vk, std::uint32_t openVk, std::uint32_t now, bool canOpen, MenuState& state)
    {
        if (vk == openVk && !(m_open && m_page == Page::Exclusions && GameInput::IsPageKey(vk)))
        {
            if (m_open)
                Close();
            else if (canOpen)
                Open(now);
            return;
        }
        if (!m_open)
            return;
        if (vk == VK_ESCAPE)
        {
            Close();
            return;
        }
        if (vk == VK_TAB)
        {
            m_page = m_page == Page::Switches ? Page::Exclusions : Page::Switches;
            return;
        }
        if (m_page == Page::Exclusions)
        {
            m_exclusions.HandleKey(vk, now);
            return;
        }
        switch (vk)
        {
        case VK_UP: case VK_NUMPAD8:
            m_selected = (m_selected + kRowCount - 1) % kRowCount;
            break;
        case VK_DOWN: case VK_NUMPAD2:
            m_selected = (m_selected + 1) % kRowCount;
            break;
        case VK_SPACE: case VK_RETURN: case VK_NUMPAD5:
            Toggle(m_selected, now, state);
            break;
        default:
            break;
        }
    }

    void MenuCore::Tick(std::uint32_t now)
    {
        for (int r = 0; r < kRowCount; ++r)
        {
            Pending& p = m_pending[r];
            if (p.active && (static_cast<LONG>(m_snap.acked[r] - p.target) >= 0 || now - p.start >= kPendingTimeoutMs))
                p.active = false;
            const float target = DisplayedOn(r, now) ? 1.0f : 0.0f;
            if (target != m_knobTo[r])
            {
                m_knobFrom[r] = KnobAt(r, now);
                m_knobTo[r] = target;
                m_knobStart[r] = now;
            }
        }
    }

    void MenuCore::ReadState(const MenuState& state, std::uint32_t now)
    {
        Snapshot s;
        s.everRead = true;
        s.readAt = now;
        // The collecting side writes the masks, then the acks, then bumps stateSeq (all interlocked).
        // The acks are read first (volatile loads keep their order; x86 loads are not reordered with
        // each other), so an ack seen here comes with the enabled mask written before it and the
        // pending row never falls back to the old state. stateSeq unchanged across the reads means one
        // consistent publish; three tries, then the last read is used.
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const LONG seq = state.stateSeq;
            for (int r = 0; r < kRowCount; ++r)
                s.acked[r] = state.ackedRequests[r];
            s.enabled = state.enabledMask;
            s.available = state.availableMask;
            s.reasons = state.reasons;
            s.mode = state.mode;
            s.skipped = state.skippedSources;
            if (state.stateSeq == seq)
                break;
        }
        m_snap = s;
    }

    Reason MenuCore::RowState(int row) const
    {
        const Reason reason = RowReason(m_snap.reasons, row);
        return reason == kReasonOk && ((m_snap.available >> row) & 1) == 0 ? kReasonStarting : reason;
    }

    bool MenuCore::DisplayedOn(int row, std::uint32_t now) const
    {
        const Pending& p = m_pending[row];
        if (p.active && static_cast<LONG>(m_snap.acked[row] - p.target) < 0 && now - p.start < kPendingTimeoutMs)
            return p.state;
        return ((m_snap.enabled >> row) & 1) != 0;
    }

    float MenuCore::KnobAt(int row, std::uint32_t now) const
    {
        const float t = static_cast<float>(now - m_knobStart[row]) / static_cast<float>(kKnobSlideMs);
        const float c = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        const float smooth = c * c * (3.0f - 2.0f * c);
        return m_knobFrom[row] + (m_knobTo[row] - m_knobFrom[row]) * smooth;
    }

    bool MenuCore::Toggle(int row, std::uint32_t now, MenuState& state)
    {
        if (!ReasonAllowsEdit(RowState(row)))
        {
            m_flashAt[row] = now;
            m_flashSet[row] = true;
            return false;
        }
        const bool on = !DisplayedOn(row, now);
        const LONG target = InterlockedIncrement(&state.toggleRequests[row]);
        m_pending[row] = Pending{ true, target, on, now };
        return true;
    }

    RowView MenuCore::Row(int row, std::uint32_t now) const
    {
        RowView v;
        v.flash = m_flashSet[row] && now - m_flashAt[row] < kFlashMs;
        const Reason reason = RowState(row);
        v.locked = !ReasonAllowsEdit(reason);
        v.on = DisplayedOn(row, now);
        v.knob = KnobAt(row, now);
        switch (reason)
        {
        case kReasonOk: break;
        case kReasonClient: v.elsewhere = true; break;       // nothing is wrong, the mode line says it once
        case kReasonSiteFailed: v.reasonLabel = MenuLabels::kStateError; break;
        case kReasonConflict: v.reasonLabel = MenuLabels::kStateConflict; break;
        case kReasonUnsafe: v.reasonLabel = MenuLabels::kStateUnsafe; break;
        case kReasonNoLocalPlayer: v.reasonLabel = MenuLabels::kStateNoPlayer; break;
        case kReasonWaiting: v.reasonLabel = MenuLabels::kStateWaiting; break;
        case kReasonRestart: v.reasonLabel = MenuLabels::kStateRestart; break;
        case kReasonListPaused: v.reasonLabel = MenuLabels::kStateListPaused; break;
        case kReasonStarting:
        default: v.reasonLabel = MenuLabels::kStateStarting; break;
        }
        if (v.locked)
            return v;
        v.pending = m_pending[row].active && static_cast<LONG>(m_snap.acked[row] - m_pending[row].target) < 0 &&
            now - m_pending[row].start < kPendingTimeoutMs;
        v.stateLabel = v.on ? MenuLabels::kStateOn : MenuLabels::kStateOff;
        if (row == kRowMinedDrops && ReasonAllowsEdit(RowState(kRowGround)) && DisplayedOn(kRowGround, now))
            v.stateLabel = MenuLabels::kStateIncluded;   // "everything from the ground" includes own drops
        return v;
    }

    std::uint16_t MenuCore::ModeLabel() const
    {
        switch (m_snap.mode)
        {
        case kModeSolo: return MenuLabels::kModeSolo;
        case kModeHost: return MenuLabels::kModeHost;
        case kModeClient: return MenuLabels::kModeClient;
        default: return MenuLabels::kModeUnknown;
        }
    }

    // ================================================================== layout

    namespace
    {
        // Panel geometry in 1080p units. The footer hangs on the lower edge.
        constexpr float kPanelW = 560.0f, kSwitchesH = 330.0f, kExclusionsH = 488.0f;
        float PanelHeight(Page page) { return page == Page::Exclusions ? kExclusionsH : kSwitchesH; }
        constexpr float kRadius = 10.0f, kBorder = 2.0f, kShadow = 8.0f;
        constexpr float kMargin = 32.0f;
        constexpr float kTextLeft = 22.0f;
        constexpr float kTitleY = 29.0f, kTitleRuleY = 54.0f, kModeY = 67.0f;
        constexpr float kRowsTop = 80.0f, kRowH = 52.0f;
        constexpr float kFooterRuleUp = 38.0f, kFooterUp = 20.0f;
        constexpr float kPillHalfW = 22.0f, kPillHalfH = 11.0f, kPillRight = 20.0f;
        constexpr float kRowTextLeft = 26.0f;
        constexpr float kTabsY = 30.0f;
        constexpr float kSearchY = 100.0f, kSearchHalfH = 15.0f, kStatusY = 132.0f;
        constexpr float kListTop = 146.0f, kListRowH = 25.0f, kInfoTop = 412.0f, kInfoLineH = 20.0f;
        constexpr float kListLeft = 30.0f, kListRight = kPanelW - 34.0f;
        constexpr float kLockedAlpha = 0.45f;

        struct Rgb { float r, g, b; };
        constexpr Rgb Srgb(int r, int g, int b) { return Rgb{ r / 255.0f, g / 255.0f, b / 255.0f }; }
        constexpr Rgb kParchment = Srgb(236, 218, 176);
        constexpr Rgb kBorderInk = Srgb(120, 88, 50);
        constexpr Rgb kInk = Srgb(46, 26, 12);
        constexpr Rgb kMuted = Srgb(96, 73, 46);
        constexpr Rgb kGold = Srgb(178, 140, 88);
        constexpr Rgb kBand = Srgb(200, 170, 115);
        constexpr Rgb kPillOn = Srgb(74, 110, 52);
        constexpr Rgb kPillOff = Srgb(150, 130, 104);
        constexpr Rgb kPillLocked = Srgb(156, 150, 140);
        constexpr Rgb kField = Srgb(247, 236, 208);
        constexpr Rgb kWarn = Srgb(140, 52, 26);
        constexpr Rgb kFlash = Srgb(196, 64, 18);

        float Round(float v) { return std::floor(v + 0.5f); }

        class FrameBuilder
        {
        public:
            FrameBuilder(MenuFrame& out, const MenuLabels::LabelSet* labels, float scale, float x0, float y0)
                : m_out(out), m_labels(labels), m_s(scale), m_x0(x0), m_y0(y0)
            {
                m_k = labels != nullptr && labels->scale > 0.0f ? scale / labels->scale : 1.0f;
                m_pixelExact = std::fabs(m_k - 1.0f) < 1e-4f;
            }

            float X(float u) const { return m_x0 + u * m_s; }
            float Y(float u) const { return m_y0 + u * m_s; }
            float S(float u) const { return u * m_s; }

            MenuSprite* Add(std::uint32_t mode)
            {
                if (m_out.count >= kMaxMenuSprites)
                {
                    m_out.truncated = true;
                    return nullptr;
                }
                MenuSprite& sprite = m_out.sprites[m_out.count++];
                sprite = MenuSprite{};
                sprite.mode = mode;
                return &sprite;
            }

            // Rounded box in px (centre and half extents).
            void Box(float cx, float cy, float hw, float hh, float radius, Rgb fill, float fillA,
                float borderW = 0.0f, Rgb border = Rgb{}, float borderA = 0.0f, float shadow = 0.0f, float shadowA = 0.0f, float grain = 0.0f)
            {
                MenuSprite* s = Add(kModePanel);
                if (s == nullptr)
                    return;
                const float margin = shadow > 0.0f ? shadow * 1.6f + 2.0f : 1.5f;
                s->rect[0] = cx; s->rect[1] = cy; s->rect[2] = hw + margin; s->rect[3] = hh + margin;
                s->uv[0] = hw; s->uv[1] = hh; s->uv[2] = radius; s->uv[3] = borderW;
                s->color[0] = fill.r; s->color[1] = fill.g; s->color[2] = fill.b; s->color[3] = fillA;
                s->color2[0] = border.r; s->color2[1] = border.g; s->color2[2] = border.b; s->color2[3] = borderA;
                s->misc2x = grain; s->misc2z = shadow; s->misc2w = shadowA;
            }

            void Pill(float cx, float cy, float knob, Rgb track, float alpha)
            {
                MenuSprite* s = Add(kModePill);
                if (s == nullptr)
                    return;
                const float hw = S(kPillHalfW), hh = S(kPillHalfH);
                s->rect[0] = cx; s->rect[1] = cy; s->rect[2] = hw + 2.0f; s->rect[3] = hh + 2.0f;
                s->uv[0] = knob; s->uv[1] = hw; s->uv[2] = hh; s->uv[3] = (std::max)(1.0f, S(1.2f));
                s->color[0] = track.r; s->color[1] = track.g; s->color[2] = track.b; s->color[3] = alpha;
                s->color2[0] = kInk.r; s->color2[1] = kInk.g; s->color2[2] = kInk.b; s->color2[3] = 0.55f;
            }

            void Chevron(float cx, float cy, float rotation, Rgb color, float alpha)
            {
                MenuSprite* s = Add(kModeChevron);
                if (s == nullptr)
                    return;
                const float arm = S(3.6f), stroke = (std::max)(1.2f, S(1.5f));
                s->rect[0] = cx; s->rect[1] = cy; s->rect[2] = s->rect[3] = arm + stroke + 2.0f;
                s->rotation = rotation;
                s->uv[0] = arm; s->uv[1] = stroke;
                s->color[0] = color.r; s->color[1] = color.g; s->color[2] = color.b; s->color[3] = alpha;
            }

            bool HasLabel(std::uint16_t id) const
            {
                return m_labels != nullptr && id < MenuLabels::kLabelCount && m_labels->rects[id].present;
            }

            // Ink width of a label in px (0 without labels).
            float InkWidth(std::uint16_t id) const
            {
                if (!HasLabel(id))
                    return 0.0f;
                const MenuLabels::LabelRect& r = m_labels->rects[id];
                return static_cast<float>(r.inkRight + 1 - r.inkLeft) * m_k;
            }

            enum Align { kLeft, kRight, kCentre };

            // Places a label strip. x is the ink's left edge (kLeft), right edge (kRight) or centre
            // (kCentre); cy is the strip's vertical centre (inkCentre: the ink's).
            void Text(std::uint16_t id, float x, float cy, Align align, Rgb color, float alpha, bool inkCentre = false)
            {
                if (!HasLabel(id))
                    return;
                const MenuLabels::LabelRect& r = m_labels->rects[id];
                const float w = r.w * m_k, h = r.h * m_k;
                float left = align == kLeft ? x - r.inkLeft * m_k
                    : align == kRight ? x - (r.inkRight + 1) * m_k
                    : x - (r.inkLeft + r.inkRight + 1) * 0.5f * m_k;
                float top = inkCentre ? cy - (r.inkTop + r.inkBottom + 1) * 0.5f * m_k : cy - 0.5f * h;
                if (m_pixelExact)
                {
                    left = Round(left);
                    top = Round(top);
                }
                MenuSprite* s = Add(kModeText);
                if (s == nullptr)
                    return;
                s->text = true;
                s->rect[0] = left + 0.5f * w; s->rect[1] = top + 0.5f * h; s->rect[2] = 0.5f * w; s->rect[3] = 0.5f * h;
                const float aw = static_cast<float>(m_labels->atlasWidth), ah = static_cast<float>(m_labels->atlasHeight);
                s->uv[0] = r.x / aw; s->uv[1] = r.y / ah; s->uv[2] = (r.x + r.w) / aw; s->uv[3] = (r.y + r.h) / ah;
                s->color[0] = color.r; s->color[1] = color.g; s->color[2] = color.b; s->color[3] = alpha;
                ++m_out.textSprites;
            }

            // Free text, one strip per character. Text that does not end before `right` is cut off with an
            // ellipsis. Returns the x behind the last character.
            float Free(const std::wstring& text, float x, float right, float cy, Rgb color, float alpha = 1.0f)
            {
                const float ellipsis = Advance(kEllipsis);
                const bool cut = x + TextWidth(text) > right;
                for (const wchar_t ch : text)
                {
                    if (cut && x + Advance(ch) + ellipsis > right)
                        return Glyph(kEllipsis, x, cy, color, alpha);
                    x = Glyph(ch, x, cy, color, alpha);
                }
                return x;
            }

            float TextWidth(const std::wstring& text) const
            {
                float width = 0.0f;
                for (const wchar_t ch : text)
                    width += Advance(ch);
                return width;
            }

        private:
            static constexpr wchar_t kEllipsis = 0x2026;

            // What the atlas does not hold becomes a question mark.
            static std::uint16_t LabelOf(wchar_t ch)
            {
                const std::uint16_t id = MenuLabels::GlyphLabel(ch);
                return id != MenuLabels::kNoLabel ? id : MenuLabels::GlyphLabel(L'?');
            }

            float Advance(wchar_t ch) const
            {
                if (ch <= L' ')
                    return S(4.0f);
                const std::uint16_t id = LabelOf(ch);
                return HasLabel(id) ? m_labels->rects[id].advance * m_k : 0.0f;
            }

            float Glyph(wchar_t ch, float x, float cy, Rgb color, float alpha)
            {
                const std::uint16_t id = LabelOf(ch);
                if (ch > L' ' && HasLabel(id))
                    Text(id, x + (m_labels->rects[id].inkLeft - static_cast<float>(MenuLabels::kStripPadX)) * m_k, cy, kLeft, color, alpha);
                return x + Advance(ch);
            }

            MenuFrame& m_out;
            const MenuLabels::LabelSet* m_labels;
            float m_s, m_x0, m_y0, m_k = 1.0f;
            bool m_pixelExact = true;
        };
    }

    void PanelPlacement(const MenuViewport& vp, Page page, float& scale, float& x0, float& y0, float& x1, float& y1)
    {
        const float width = static_cast<float>(vp.width), height = static_cast<float>(vp.height), panelH = PanelHeight(page);
        float s = MenuLabels::ScaleForHeight(vp.height);
        const float fitW = width / (kPanelW + 2.0f * kMargin);   // very narrow windows
        const float fitH = height / (panelH + 2.0f * kMargin);
        s = (std::min)(s, (std::min)(fitW, fitH));
        if (s <= 0.0f)
            s = 0.1f;
        const float pw = Round(kPanelW * s), ph = Round(panelH * s), m = kMargin * s;
        using LootConfig::MenuPosition;
        const float x = vp.position == MenuPosition::Center ? (width - pw) * 0.5f : vp.position == MenuPosition::RightCenter ? width - m - pw : m;
        const float y = vp.position == MenuPosition::LeftTop ? m : vp.position == MenuPosition::LeftBottom ? height - m - ph : (height - ph) * 0.5f;
        scale = s;
        x0 = Round(x);
        y0 = Round(y);
        x1 = x0 + pw;
        y1 = y0 + ph;
    }

    namespace
    {
        void BuildSwitches(FrameBuilder& b, const MenuCore& core, std::uint32_t now)
        {
            const std::uint16_t rowLabels[4] = { MenuLabels::kRowLabel0, MenuLabels::kRowLabel1, MenuLabels::kRowLabel2, MenuLabels::kRowLabel3 };
            const std::uint16_t rowSubs[4] = { MenuLabels::kRowSub0, MenuLabels::kRowSub1, MenuLabels::kRowSub2, MenuLabels::kRowSub3 };
            for (int r = 0; r < kRowCount; ++r)
            {
                const RowView v = core.Row(r, now);
                const float top = kRowsTop + kRowH * static_cast<float>(r);
                const float a = v.locked ? kLockedAlpha : 1.0f;
                if (r == core.Selected())
                    b.Box(b.X(kPanelW * 0.5f), b.Y(top + kRowH * 0.5f), b.S(kPanelW * 0.5f - 8.0f), b.S(kRowH * 0.5f - 2.0f), b.S(7.0f), kBand, 0.45f);

                b.Text(rowLabels[r], b.X(kRowTextLeft), b.Y(top + 17.0f), FrameBuilder::kLeft, kInk, a);
                if (v.reasonLabel != MenuLabels::kNoLabel)
                    b.Text(v.reasonLabel, b.X(kRowTextLeft), b.Y(top + 37.0f), FrameBuilder::kLeft, v.flash ? kFlash : kWarn, v.flash ? 1.0f : 0.92f);
                else
                    b.Text(rowSubs[r], b.X(kRowTextLeft), b.Y(top + 37.0f), FrameBuilder::kLeft, kMuted, 1.0f);

                const float pillX = b.X(kPanelW - kPillRight - kPillHalfW), pillY = b.Y(top + kRowH * 0.5f);
                b.Pill(pillX, pillY, v.knob, v.locked ? kPillLocked : (v.on ? kPillOn : kPillOff), v.elsewhere ? kLockedAlpha : a);
                if (!v.locked && v.stateLabel != MenuLabels::kNoLabel)
                    b.Text(v.stateLabel, b.X(kPanelW - kPillRight - 2.0f * kPillHalfW - 10.0f), pillY + b.S(1.0f), FrameBuilder::kRight,
                        v.elsewhere || v.stateLabel == MenuLabels::kStateIncluded ? kMuted : kInk, 1.0f);
            }
        }

        void BuildExclusions(FrameBuilder& b, const MenuCore& core, std::uint32_t now)
        {
            const ExclusionPage& page = core.Exclusions();
            const std::string& search = page.Search();
            const float cy = b.Y(kSearchY), left = b.X(kTextLeft + 10.0f);
            b.Box(b.X(kPanelW * 0.5f), cy, b.S(kPanelW * 0.5f - kTextLeft), b.S(kSearchHalfH), b.S(6.0f), kField, 0.85f,
                (std::max)(1.0f, b.S(1.2f)), kMuted, 0.8f);
            const float textEnd = b.Free(std::wstring(search.begin(), search.end()), left, b.X(kPanelW - kTextLeft - 10.0f), cy, kInk);
            const float caretW = (std::max)(0.5f, b.S(0.8f));
            b.Box(textEnd + b.S(2.0f), cy, caretW, b.S(10.0f), 0.0f, kInk, 0.9f);
            if (search.empty())
                b.Text(MenuLabels::kSearchHint, left + b.S(8.0f), cy, FrameBuilder::kLeft, kMuted, 0.75f);

            const float right = b.X(kListRight);
            bool warning = false;
            const std::wstring status = page.StatusLine(core.SkippedSources(), now, warning);
            b.Free(status, b.X(kTextLeft), right, b.Y(kStatusY), warning ? kWarn : kMuted);

            const std::vector<PageRow>& rows = page.Rows();
            const std::size_t first = page.FirstVisible(), last = (std::min)(rows.size(), first + ExclusionPage::kVisibleRows);
            static const std::wstring kExcluded = L"ausgeschlossen";
            for (std::size_t i = first; i < last; ++i)
            {
                const PageRow& row = rows[i];
                const float y = b.Y(kListTop + kListRowH * (static_cast<float>(i - first) + 0.5f));
                if (i == page.Selected())
                    b.Box(b.X(kPanelW * 0.5f), y, b.S(kPanelW * 0.5f - 16.0f), b.S(kListRowH * 0.5f - 1.0f), b.S(6.0f), kBand, 0.55f);
                const std::wstring title = page.TitleOf(row, now);
                if (row.kind == RowKind::Heading)
                {
                    const float end = b.Free(title, b.X(kTextLeft), right, y, kMuted);
                    b.Box((end + b.S(8.0f) + right) * 0.5f, y, (right - end - b.S(8.0f)) * 0.5f, (std::max)(0.5f, b.S(0.6f)), 0.0f, kGold, 0.6f);
                    continue;
                }
                float limit = right;
                if (row.excluded)
                {
                    limit -= b.TextWidth(kExcluded);
                    b.Free(kExcluded, limit, right + 1.0f, y, kWarn);
                    limit -= b.S(12.0f);
                }
                const bool warn = row.kind == RowKind::Reset && page.ConfirmsReset(now);
                const float end = b.Free(title, b.X(kListLeft), limit, y, warn ? kWarn : row.kind == RowKind::Note ? kMuted : kInk);
                const std::wstring detail = page.DetailOf(row);
                if (!detail.empty() && limit - end > b.S(60.0f))
                    b.Free(detail, end + b.S(10.0f), limit, y, kMuted, 0.85f);
            }
            if (rows.size() > ExclusionPage::kVisibleRows)   // where in the list
            {
                const float track = kListRowH * static_cast<float>(ExclusionPage::kVisibleRows), all = static_cast<float>(rows.size());
                const float thumb = (std::max)(12.0f, track * static_cast<float>(last - first) / all);
                const float top = (track - thumb) * static_cast<float>(first) / (all - static_cast<float>(last - first));
                b.Box(b.X(kPanelW - 11.0f), b.Y(kListTop + top + thumb * 0.5f), b.S(2.0f), b.S(thumb * 0.5f), b.S(2.0f), kBorderInk, 0.55f);
            }
            for (int line = 0; line < 2; ++line)
                b.Free(page.InfoLine(line), b.X(kTextLeft), right, b.Y(kInfoTop + kInfoLineH * static_cast<float>(line)), kMuted);
        }
    }

    bool BuildFrame(const MenuCore& core, const MenuViewport& vp, MenuFrame& out)
    {
        out.count = 0;
        out.truncated = false;
        out.textSprites = 0;
        out.labelVersion = vp.labels != nullptr ? vp.labels->version : 0;
        if (vp.width < 64 || vp.height < 64 || vp.width > 16384 || vp.height > 16384)
            return false;

        float s = 1.0f, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        PanelPlacement(vp, core.CurrentPage(), s, x0, y0, x1, y1);
        const float panelH = PanelHeight(core.CurrentPage());
        out.scale = s;
        out.panelX0 = x0; out.panelY0 = y0; out.panelX1 = x1; out.panelY1 = y1;
        FrameBuilder b(out, vp.labels, s, x0, y0);
        const float pw = x1 - x0, ph = y1 - y0;
        const float shadow = b.S(kShadow);
        out.boundsX0 = x0 - shadow * 1.6f - 2.0f;
        out.boundsY0 = y0 - shadow * 1.6f - 2.0f;
        out.boundsX1 = x1 + shadow * 1.6f + 2.0f;
        out.boundsY1 = y1 + shadow * 1.6f + 2.0f;

        // Panel: parchment with border, drop shadow and grain.
        b.Box(x0 + 0.5f * pw, y0 + 0.5f * ph, 0.5f * pw, 0.5f * ph, b.S(kRadius), kParchment, 0.96f,
            (std::max)(1.0f, b.S(kBorder)), kBorderInk, 1.0f, shadow, 0.42f, 1.0f);

        // Title, rule, mode line.
        b.Text(MenuLabels::kTitle, b.X(kTextLeft), b.Y(kTitleY), FrameBuilder::kLeft, kInk, 1.0f);
        const float ruleH = (std::max)(0.5f, b.S(0.75f));
        b.Box(b.X(kPanelW * 0.5f), b.Y(kTitleRuleY), b.S(kPanelW * 0.5f - 16.0f), ruleH, ruleH, kGold, 0.95f);
        const bool server = core.ModeLabel() == MenuLabels::kModeClient;    // explains the pale switches, so it goes first
        if (core.UpdateNotice() && !server)
            b.Text(MenuLabels::kNoticeUpdateMinimap, b.X(kTextLeft), b.Y(kModeY), FrameBuilder::kLeft, kWarn, 1.0f);
        else
            b.Text(core.ModeLabel(), b.X(kTextLeft), b.Y(kModeY), FrameBuilder::kLeft, server ? kInk : kMuted, 1.0f);

        // Page tabs, right-aligned. Without the subclass Tab stays the game's key, so there is one page.
        const bool fallback = core.Input() == InputKind::Fallback;
        if (!fallback)
        {
            float right = b.X(kPanelW - kTextLeft);
            for (const auto& tab : { std::make_pair(MenuLabels::kTabExclusions, Page::Exclusions), std::make_pair(MenuLabels::kTabSwitches, Page::Switches) })
            {
                const float w = b.InkWidth(tab.first);
                const bool active = core.CurrentPage() == tab.second;
                b.Text(tab.first, right, b.Y(kTabsY), FrameBuilder::kRight, active ? kInk : kMuted, active ? 1.0f : 0.7f);
                if (active)
                    b.Box(right - 0.5f * w, b.Y(kTabsY + 13.0f), 0.5f * w, (std::max)(0.75f, b.S(1.0f)), 0.0f, kBorderInk, 1.0f);
                right -= w + b.S(16.0f);
            }
        }

        if (core.CurrentPage() == Page::Switches)
            BuildSwitches(b, core, vp.nowMs);
        else
            BuildExclusions(b, core, vp.nowMs);

        // Footer: rule, then the key hints left to right; gaps shrink (and the last hint goes)
        // when the text does not fit.
        b.Box(b.X(kPanelW * 0.5f), b.Y(panelH - kFooterRuleUp), b.S(kPanelW * 0.5f - 16.0f), (std::max)(0.5f, b.S(0.6f)), (std::max)(0.5f, b.S(0.6f)), kGold, 0.6f);
        struct Segment { std::uint16_t id; bool chevrons; };
        Segment segments[5];
        int segmentCount = 0;
        segments[segmentCount++] = Segment{ MenuLabels::kFooterClose, false };
        if (fallback)
        {
            segments[segmentCount++] = Segment{ MenuLabels::kFooterNumSelect, false };
            segments[segmentCount++] = Segment{ MenuLabels::kFooterNumToggle, false };
        }
        else if (core.CurrentPage() == Page::Switches)
        {
            segments[segmentCount++] = Segment{ MenuLabels::kFooterSelect, true };
            segments[segmentCount++] = Segment{ MenuLabels::kFooterToggle, false };
            segments[segmentCount++] = Segment{ MenuLabels::kFooterTabExclusions, false };
        }
        else
        {
            const ExclusionPage& page = core.Exclusions();
            if (page.Selected() < page.Rows().size())
            {
                const PageRow& row = page.Rows()[page.Selected()];
                segments[segmentCount++] = Segment{ MenuLabels::kFooterSelect, true };
                segments[segmentCount++] = Segment{ row.kind == RowKind::Reset ? MenuLabels::kFooterReset :
                    row.excluded ? MenuLabels::kFooterAllow : MenuLabels::kFooterExclude, false };
            }
            segments[segmentCount++] = Segment{ MenuLabels::kFooterTabSwitches, false };
        }
        const float chevronW = b.S(24.0f);
        const float available = b.S(kPanelW - 2.0f * kTextLeft);
        float gap = b.S(18.0f);
        for (;;)
        {
            float total = 0.0f;
            for (int i = 0; i < segmentCount; ++i)
                total += b.InkWidth(segments[i].id) + (segments[i].chevrons ? chevronW : 0.0f);
            total += gap * static_cast<float>(segmentCount - 1);
            if (total <= available || segmentCount <= 1)
                break;
            if (gap > b.S(10.0f))
                gap = b.S(10.0f);
            else
                --segmentCount;
        }
        float x = b.X(kTextLeft);
        const float fy = b.Y(panelH - kFooterUp);
        for (int i = 0; i < segmentCount; ++i)
        {
            if (segments[i].chevrons)
            {
                b.Chevron(x + b.S(4.5f), fy + b.S(0.5f), -1.5707963f, kMuted, 1.0f);   // up
                b.Chevron(x + b.S(13.5f), fy + b.S(0.5f), 1.5707963f, kMuted, 1.0f);   // down
                x += chevronW;
            }
            b.Text(segments[i].id, x, fy, FrameBuilder::kLeft, kMuted, 1.0f);
            x += b.InkWidth(segments[i].id) + gap;
        }
        return out.count > 0;
    }

    // ================================================================== the instance

    namespace
    {
        LogSink g_log = nullptr;
        std::atomic<bool> g_isOpen{ false };             // mirrors g_core.IsOpen()

        std::mutex g_mutex;                              // everything down to g_noOpenLogged
        bool g_active = true;                            // SetActive
        MenuCore g_core;
        LootConfig::MenuConfig g_config;                 // menuVk: the key in this session
        Environment g_environment;                       // as of the last Tick
        std::uint32_t g_lastDrawn = 0;                   // or when the menu opened
        bool g_oldMinimapChecked = false;
        const char* g_noOpenLogged = nullptr;            // last reported reason why a press did not open it

        // worker only
        GameInput::KeyPoller g_poller;
        std::uint32_t g_initTick = 0, g_lastInstallTry = 0, g_lastBakeTry = 0;
        bool g_installFailed = false;
        int g_bakeFailures = 0;
        std::string g_bakeError;
        bool g_summaryLogged = false, g_lateInstallPending = false;

        constexpr std::uint32_t kNothingDrawnMs = 1000;
        constexpr int kMaxBakeFailures = 5;

        void Log(const std::string& line)
        {
            g_log(("[Loot] menu | " + line).c_str());
        }

        std::string KeyName(std::uint32_t vk) { return LootConfig::KeyConfigName(vk); }

        // nullptr: the menu may open.
        const char* WhyNotOpen()
        {
            return !g_active ? "the mod is switched off"
                : !g_environment.foreground ? "the game is not in front"
                : g_environment.cursorVisible ? "a window of the game is open"
                : State().playerKnown == 0 ? "the own player is not recognised yet"
                : !g_environment.canDraw ? "the overlay cannot draw (Vulkan layer missing or output not supported)"
                : nullptr;
        }

        void PublishOpenLocked()
        {
            const bool open = g_core.IsOpen();
            GameInput::SetMode(g_core.KeyMode(WhyNotOpen() == nullptr));
            if (g_isOpen.exchange(open) != open)
                InterlockedExchange(&State().menuOpen, open ? 1 : 0);
        }

        // Keys, closing and animation. Both threads, but only the worker may open the menu: that path
        // logs and looks for the old minimap, and the present thread must never touch a file.
        void PumpLocked(std::uint32_t now, bool worker)
        {
            MenuState& state = State();
            const bool focusLost = GameInput::ConsumeFocusLost();
            if (g_core.IsOpen() && (focusLost || WhyNotOpen() != nullptr))
                g_core.Close();

            std::uint32_t vk = 0;
            while ((worker || g_core.IsOpen()) && GameInput::PopPress(vk))
            {
                const bool opening = vk == g_config.menuVk && !g_core.IsOpen();
                if (opening && !g_oldMinimapChecked)
                {
                    g_oldMinimapChecked = true;
                    if (LegacyMinimap::IsRunning(now))
                    {
                        g_config.menuVk = VK_F8;
                        GameInput::SetOpenKey(VK_F8);
                        g_core.SetUpdateNotice();
                        Log("an old Minimap Plus with its own loot menu is running: using F8 in this session. Please update Minimap Plus");
                        vk = VK_F8;
                    }
                }
                const char* const reason = opening ? WhyNotOpen() : nullptr;
                if (reason != nullptr && reason != g_noOpenLogged)
                {
                    g_noOpenLogged = reason;
                    Log(std::string("not opened: ") + reason);
                }
                if (opening || g_core.NeedsRead(now))
                    g_core.ReadState(state, now);        // decide and draw on fresh values
                g_core.HandleKey(vk, g_config.menuVk, now, reason == nullptr, state);
                if (opening && g_core.IsOpen())
                    g_lastDrawn = now;
            }
            if (g_core.IsOpen() && g_core.NeedsRead(now))
                g_core.ReadState(state, now);
            g_core.Tick(now);
            PublishOpenLocked();
        }

        void BakeLabels(std::uint32_t height, std::uint32_t openVk, std::uint32_t now)
        {
            g_lastBakeTry = now;
            std::shared_ptr<MenuLabels::LabelSet> set = MenuLabels::Bake(height, openVk, &g_bakeError);
            if (set == nullptr)
                ++g_bakeFailures;
            else
                MenuLabels::Publish(std::move(set));
        }

        void TryInstall(std::uint32_t openVk, std::uint32_t now)
        {
            g_lastInstallTry = now;
            g_installFailed = GameInput::TryInstall(openVk) == GameInput::InstallResult::Failed;
        }

        // One line once input and labels are known, one more if the window came later.
        void LogSummary(std::uint32_t openVk, std::uint32_t now)
        {
            const bool installed = GameInput::Installed();
            if (g_summaryLogged)
            {
                if (installed && g_lateInstallPending)
                {
                    g_lateInstallPending = false;
                    Log("input=subclass (window found late)");
                }
                else if (!installed && !g_lateInstallPending)
                {
                    g_lateInstallPending = true;
                    Log("the game closed its window: waiting for a new one");
                }
                return;
            }
            const std::shared_ptr<const MenuLabels::LabelSet> labels = MenuLabels::Current();
            if ((!installed && now - g_initTick < 30000) || (labels == nullptr && g_bakeFailures < kMaxBakeFailures))
                return;
            g_summaryLogged = true;
            g_lateInstallPending = !installed;
            char text[160];
            if (labels != nullptr)
                std::snprintf(text, sizeof(text), "labels=%up %.0f ms, %u in a fallback font, %u with missing glyphs", labels->bakedHeight, labels->bakeMs,
                    labels->fallbackLabels, labels->missingGlyphLabels);
            else
                std::snprintf(text, sizeof(text), "labels=failed (%s)", g_bakeError.c_str());
            Log(std::string("input=") + (installed ? "subclass" : g_installFailed ? "polling (subclass failed)" : "polling (no window)") +
                " key=" + KeyName(openVk) + " | " + text);
        }
    }

    void Initialize(LogSink log, const LootConfig::MenuConfig& config, std::uint32_t nowMs)
    {
        g_log = log;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_core = MenuCore{};
            g_config = config;
            g_environment = Environment{};
            g_oldMinimapChecked = false;
            g_noOpenLogged = nullptr;
            PublishOpenLocked();
        }
        g_poller = GameInput::KeyPoller{};
        g_initTick = nowMs;
        g_bakeFailures = 0;
        g_summaryLogged = g_lateInstallPending = false;
        // First bake at the primary screen height; the present thread asks for its own later.
        const int screenHeight = GetSystemMetrics(SM_CYSCREEN);
        BakeLabels(static_cast<std::uint32_t>(screenHeight > 0 ? screenHeight : 1080), config.menuVk, nowMs);
        TryInstall(config.menuVk, nowMs);
    }

    void SetOptions(const LootConfig::MenuConfig& config)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_config.position = config.position;
        if (config.menuVk == g_config.menuVk || g_core.UpdateNotice())   // F8 stays while the old minimap runs
            return;
        g_config.menuVk = config.menuVk;
        GameInput::SetOpenKey(config.menuVk);
        Log("key=" + KeyName(config.menuVk));
    }

    void Tick(std::uint32_t nowMs, const Environment& environment)
    {
        std::uint32_t openVk = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            openVk = g_config.menuVk;
        }
        if (!GameInput::Installed() && nowMs - g_lastInstallTry >= 1000)
            TryInstall(openVk, nowMs);
        const bool subclass = GameInput::Installed();
        if (subclass)
            g_poller = GameInput::KeyPoller{};           // forgets what was pressed when it was read last
        else
        {
            const std::uint32_t keys[] = { openVk, VK_NUMPAD8, VK_NUMPAD2, VK_NUMPAD5 };
            g_poller.Poll(keys, 4, environment.foreground, &GetAsyncKeyState, &GameInput::PushPress);
        }
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_environment = environment;
            if (environment.foreground)
                InterlockedExchange(&State().gameUiOpen, environment.cursorVisible ? 1 : 0);
            g_core.SetInputKind(subclass ? InputKind::Subclass : InputKind::Fallback);
            if (g_core.IsOpen() && static_cast<std::int32_t>(nowMs - g_lastDrawn) > static_cast<std::int32_t>(kNothingDrawnMs))
            {
                g_core.Close();
                Log("closed: nothing was drawn for a second");
            }
            PumpLocked(nowMs, true);
            openVk = g_config.menuVk;
        }

        // Labels: bake for the height the present thread wants, at most once a second; give up after
        // some failures (the panel and the pills still draw).
        if (g_bakeFailures < kMaxBakeFailures && nowMs - g_lastBakeTry >= 1000)
        {
            const std::uint32_t wanted = MenuLabels::RequestedHeight();
            const std::shared_ptr<const MenuLabels::LabelSet> current = MenuLabels::Current();
            if (current == nullptr || (wanted != 0 && current->bakedHeight != wanted) || current->openVk != openVk)
                BakeLabels(wanted != 0 ? wanted : (current != nullptr ? current->bakedHeight : 1080), openVk, nowMs);
        }
        LogSummary(openVk, nowMs);
    }

    void SetExclusions(const ExclusionView& view)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_core.Exclusions().SetView(view);
    }

    void SetSeenItems(const std::vector<std::uint32_t>& ids)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_core.Exclusions().SetSeen(ids);
    }

    std::vector<LootConfig::ListChange> TakeListChanges()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_core.Exclusions().TakeChanges();
    }

    void SetListResult(LootConfig::ChangeResult result, std::uint32_t nowMs)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_core.Exclusions().SetResult(result, nowMs);
    }

    void Shutdown()
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_core.Close();
            g_environment = Environment{};               // a late Pump cannot open it again
            PublishOpenLocked();
        }
        GameInput::Uninstall();
    }

    void SetActive(bool active)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_active == active)
            return;
        g_active = active;
        g_core.Close();
        for (std::uint32_t vk = 0; GameInput::PopPress(vk);) {}
        PublishOpenLocked();
    }

    bool IsOpen()
    {
        return g_isOpen.load(std::memory_order_acquire);
    }

    bool Pump(std::uint32_t nowMs)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        PumpLocked(nowMs, false);
        return g_core.IsOpen();
    }

    bool BuildMenuFrame(MenuViewport vp, MenuFrame& out)
    {
        MenuLabels::RequestHeight(vp.height);
        std::lock_guard<std::mutex> lock(g_mutex);
        vp.position = g_config.position;
        return g_core.IsOpen() && BuildFrame(g_core, vp, out);
    }

    void NoteDrawn(std::uint32_t nowMs)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_lastDrawn = nowMs;
    }

    void CloseAfterError()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_core.Close();
        g_environment.canDraw = false;
        PublishOpenLocked();
    }
}
