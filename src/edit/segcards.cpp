// SegmentCards (Theme.cs) port: the segment list as owner-drawn cards, plus the edit-mode font cache.
#include "segcards.h"
#include "cardlist.h"
#include <algorithm>
#include <map>

namespace edit {

// ------------------------------------------------------------------------------------------------ fonts

namespace {

enum FontKind { kUi, kUiBold, kMono, kMonoLarge, kSmall, kIconsSmall };

// One font per (DPI, kind) for the life of the process: a handful of handles, no ownership questions for callers.
HFONT CachedFont(int dpi, FontKind kind) {
    static std::map<std::pair<int, int>, HFONT> cache;
    if (dpi <= 0) dpi = 96;
    HFONT& f = cache[{dpi, (int)kind}];
    if (f) return f;
    const wchar_t* face = L"Segoe UI";
    float pt = 9;
    int weight = FW_NORMAL;
    switch (kind) {
    case kUi: break;
    case kUiBold: weight = FW_SEMIBOLD; break;
    case kMono: face = L"Consolas"; pt = 10; break;
    case kMonoLarge: face = L"Consolas"; pt = 12.5f; weight = FW_BOLD; break;
    case kSmall: pt = 8; break;
    case kIconsSmall: face = L"Segoe MDL2 Assets"; pt = 8; break;
    }
    f = CreateFontW(-(int)(pt * dpi / 72.0 + 0.5), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    return f;
}

}  // namespace

namespace theme {
HFONT UiFont(int dpi, bool bold) { return CachedFont(dpi, bold ? kUiBold : kUi); }
HFONT MonoFont(int dpi, bool large) { return CachedFont(dpi, large ? kMonoLarge : kMono); }
HFONT SmallFont(int dpi) { return CachedFont(dpi, kSmall); }
HFONT CheckFont(int dpi) { return CachedFont(dpi, kIconsSmall); }
}  // namespace theme

// ------------------------------------------------------------------------------------------------ SegmentCards

struct SegmentCards::Impl : CardList {
    SegmentCards& sc;
    SegmentCardsCallbacks cb;
    int dragFrom = -1, dropAt = -1, downY = 0;
    bool dragging = false;

    Impl(SegmentCards& s, SegmentCardsCallbacks c) : sc(s), cb(std::move(c)) {}

    RECT ToggleRect(const RECT& item) const {
        int s = S(20), x = item.right - s - S(14), y = item.top + (ItemH() - s) / 2;
        return {x, y, x + s, y + s};
    }
    bool OnToggle(int i, POINT p) const {
        RECT r = ToggleRect(ItemRect(i));
        return PtInRect(&r, p) != 0;
    }

    void DrawAbove() override {
        if (!dragging || dropAt < 0) return;
        const float y = (float)(Top() + dropAt * ItemH() - scrollY);
        canvas.Round({F(10), y - F(2), w - F(10), y + F(2)}, F(2), theme::Accent);
    }

    void DrawCard(int index, const RECT& b) override {
        if (!sc.segments || index >= (int)sc.segments->size()) return;
        const Segment& s = (*sc.segments)[index];
        HDC dc = canvas.Dc();
        bool current = index == sc.current, marked = current || (sc.marked && sc.marked->count(index));
        const auto& pal = Palette();
        int n = (int)pal.size();
        COLORREF color = n == 0 ? theme::Accent : pal[((s.color % n) + n) % n];
        COLORREF mark = s.enabled ? color : theme::Faint;

        ui::RectF card = CardRect(b);
        float cardH = card.y1 - card.y0;
        COLORREF bg = marked ? theme::CardSelected : index == hoverIndex ? theme::CardHover : theme::Card;
        canvas.Round(card, F(8), bg);
        if (marked) canvas.Round(card, F(8), current ? color : theme::Dim, 255, current ? F(1.6f) : F(1));
        canvas.Round({card.x0, card.y0, card.x0 + F(5), card.y1}, F(2.5f), mark);  // color strip

        float bs = (float)S(24), bx = card.x0 + F(14), by = card.y0 + (cardH - bs) / 2;
        canvas.Circle(bx + bs / 2, by + bs / 2, bs / 2, mark);
        RECT badge = {(LONG)bx, (LONG)by, (LONG)(bx + bs), (LONG)(by + bs)};
        canvas.Text(theme::UiFont(dpi, true), std::to_wstring(index + 1), badge, RGB(255, 255, 255),
                 DT_CENTER | DT_VCENTER);

        COLORREF fg = s.enabled ? theme::Text : theme::Faint;
        int tx = (int)(bx + bs) + S(10);
        RECT toggle = ToggleRect(b);
        int textRight = toggle.left - S(8);
        RECT line1 = {tx, (int)card.y0 + S(5), textRight, (int)card.y0 + S(5) + (int)(cardH / 2) - S(3)};
        RECT line2 = {tx, line1.bottom, textRight, line1.bottom + (int)(cardH / 2) - S(6)};
        const UINT flags = DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS;

        auto fmt = [&](double t) { return sc.fmt ? sc.fmt(t) : Fmt(t); };
        std::wstring times = fmt(s.start) + L"  \x2192  " + fmt(s.end);
        HFONT uiFont = theme::UiFont(dpi), bold = theme::UiFont(dpi, true), small = theme::SmallFont(dpi);
        canvas.Text(uiFont, times, line1, fg, flags);
        if (sc.warning) {
            std::wstring warn = sc.warning(index);
            if (!warn.empty()) {
                int tw = ui::TextSize(dc, uiFont, times).cx + S(10);
                RECT wr = {line1.left + tw, line1.top, line1.right, line1.bottom};
                canvas.Text(small, L"\x26A0 " + warn, wr, theme::Warn, DT_RIGHT | DT_VCENTER | DT_END_ELLIPSIS);
            }
        }
        std::wstring dur = ui::StripZeroHours(Fmt(s.Duration()));
        canvas.Text(bold, dur, line2, fg, DT_RIGHT | DT_VCENTER);
        int durW = ui::TextSize(dc, bold, dur).cx + S(8);
        bool named = !s.name.empty();
        std::wstring label = named ? s.name : s.enabled ? L"No label" : L"Excluded";
        if (!s.tags.empty()) {
            std::wstring tags = s.tags;
            for (size_t p = 0; (p = tags.find(L", ", p)) != std::wstring::npos; p += 3) tags.replace(p, 2, L"  #");
            label += L"   #" + tags;
        }
        RECT lr = {line2.left, line2.top, line2.right - durW, line2.bottom};
        canvas.Text(named ? uiFont : small, label, lr, named ? fg : theme::Faint, flags);

        DrawCheck(toggle, s.enabled, color);
    }

    // ---- mouse ----
    void OnDown(POINT p) override {
        int i = IndexAt(p.y);
        if (i < 0) return;
        if (OnToggle(i, p)) {
            if (cb.toggleRequested) cb.toggleRequested(i);
            return;
        }
        dragFrom = i;
        downY = p.y;
        SetCapture(hwnd);
    }

    void OnDoubleClick(POINT p) override {  // the first click already selected; a double-click edits (or toggles again)
        int i = IndexAt(p.y);
        if (i < 0) return;
        if (OnToggle(i, p)) {
            if (cb.toggleRequested) cb.toggleRequested(i);
        } else if (cb.editRequested) {
            cb.editRequested(i);
        }
    }

    bool OnDrag(POINT p, WPARAM mk) override {
        if (dragFrom < 0 || !(mk & MK_LBUTTON)) return false;
        if (!dragging && std::abs(p.y - downY) > S(6)) dragging = true;
        if (dragging) {
            if (p.y < S(10)) ScrollTo(scrollY - ItemH() / 3);
            else if (p.y > h - S(10)) ScrollTo(scrollY + ItemH() / 3);
            dropAt = std::clamp((int)(p.y - Top() + scrollY + ItemH() / 2) / ItemH(), 0, count);
            Invalidate();
        }
        return true;
    }

    void OnUp(WPARAM mk) override {
        int from = dragFrom, drop = dropAt;
        bool wasDragging = dragging;
        dragFrom = dropAt = -1;  // before ReleaseCapture, so WM_CAPTURECHANGED sees no drag
        dragging = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (from < 0) return;
        if (wasDragging) {
            Invalidate();
            int to = drop > from ? drop - 1 : drop;
            if (to != from && to >= 0 && cb.reorder) cb.reorder(from, to);
        } else if (cb.itemClicked) {
            cb.itemClicked(from, (uint32_t)(mk & (MK_CONTROL | MK_SHIFT)));
        }
    }

    void OnCaptureLost() override {
        if (dragFrom < 0) return;
        dragFrom = dropAt = -1;
        dragging = false;
        Invalidate();
    }

    void OnRightClick(POINT p) override {
        if (!cb.contextMenu) return;
        int i = IndexAt(p.y);
        ClientToScreen(hwnd, &p);
        cb.contextMenu(p, i);
    }
};

bool SegmentCards::Create(HINSTANCE inst, HWND parent, SegmentCardsCallbacks cb) {
    impl_ = std::make_unique<Impl>(*this, std::move(cb));
    if (!impl_->Create(inst, parent, L"FastPlay.EditSegmentCards")) return false;
    Refresh();
    return true;
}

SegmentCards::SegmentCards() = default;
SegmentCards::~SegmentCards() = default;

HWND SegmentCards::Hwnd() const { return impl_ ? impl_->hwnd : nullptr; }

void SegmentCards::SetDpi(int dpi) {
    if (impl_) impl_->SetDpi(dpi);
}

void SegmentCards::Refresh() {
    if (impl_) impl_->SetCount(segments ? (int)segments->size() : 0);
}

void SegmentCards::EnsureVisible(int index) {
    if (impl_) impl_->EnsureVisible(index);
}

}  // namespace edit
