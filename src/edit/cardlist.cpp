#include "cardlist.h"
#include "segcards.h"

namespace edit {

namespace {

const wchar_t kCheckGlyph[] = L"\xE73E";  // Segoe MDL2 Assets "CheckMark"

// Dark scrollbar where the OS has the theme (Windows 10 1809+); uxtheme is looked up so FastPlay needn't link it.
void DarkScrollbar(HWND h) {
    using SetThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
    static SetThemeFn fn = [] {
        HMODULE m = LoadLibraryW(L"uxtheme.dll");
        return m ? (SetThemeFn)GetProcAddress(m, "SetWindowTheme") : nullptr;
    }();
    if (fn) fn(h, L"DarkMode_Explorer", nullptr);
}

}  // namespace

bool CardList::Create(HINSTANCE inst, HWND parent, const wchar_t* className) {
    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);  // fails harmlessly when already registered
    const UINT d = parent ? GetDpiForWindow(parent) : 0;
    dpi = d ? (int)d : 96;
    CreateWindowExW(0, className, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_VSCROLL, 0, 0, 10, 10, parent, nullptr,
                    inst, this);
    if (!hwnd) return false;
    DarkScrollbar(hwnd);
    UpdateScrollbar();
    return true;
}

CardList::~CardList() {
    if (hwnd) DestroyWindow(hwnd);
}

void CardList::SetDpi(int value) {
    if (value <= 0 || value == dpi) return;
    dpi = value;
    UpdateScrollbar();
    Invalidate();
}

void CardList::SetCount(int value) {
    count = value;
    if (hoverIndex >= count) hoverIndex = -1;
    UpdateScrollbar();
    Invalidate();
}

void CardList::EnsureVisible(int index) {
    if (index < 0 || index >= count) return;
    const int top = Top() + index * ItemH();
    int scroll = scrollY;
    if (top < scroll) scroll = top - Top();
    else if (top + ItemH() > scroll + h) scroll = top + ItemH() - h + Top();
    ScrollTo(scroll);
    Invalidate();
}

void CardList::Invalidate() {
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

RECT CardList::ItemRect(int index) const {
    const int y = Top() + index * ItemH() - scrollY;
    return {0, y, w, y + ItemH()};
}

ui::RectF CardList::CardRect(const RECT& item) const {
    return {item.left + F(8), item.top + F(3), item.right - F(8), item.bottom - F(3)};
}

int CardList::IndexAt(int y) const {
    const int off = y - Top() + scrollY, i = off / ItemH();
    return off >= 0 && i < count ? i : -1;
}

void CardList::UpdateScrollbar() {
    if (!hwnd) return;
    scrollY = std::clamp(scrollY, 0, MaxScroll());
    SCROLLINFO si = {sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS};
    si.nMin = 0;
    si.nMax = ContentH() - 1;
    si.nPage = (UINT)std::max(0, h);
    si.nPos = scrollY;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
}

void CardList::ScrollTo(int y) {
    y = std::clamp(y, 0, MaxScroll());
    if (y == scrollY) return;
    scrollY = y;
    SetScrollPos(hwnd, SB_VERT, scrollY, TRUE);
    Invalidate();
}

void CardList::OnVScroll(int code) {
    int y = scrollY;
    switch (code) {
    case SB_LINEUP: y -= ItemH() / 3; break;
    case SB_LINEDOWN: y += ItemH() / 3; break;
    case SB_PAGEUP: y -= h; break;
    case SB_PAGEDOWN: y += h; break;
    case SB_TOP: y = 0; break;
    case SB_BOTTOM: y = MaxScroll(); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO si = {sizeof si, SIF_TRACKPOS};
        GetScrollInfo(hwnd, SB_VERT, &si);
        y = si.nTrackPos;
        break;
    }
    default: return;
    }
    ScrollTo(y);
}

void CardList::Paint() {
    canvas.Fill(0, 0, w, h, theme::Panel);
    const int first = std::max(0, IndexAt(0)), last = IndexAt(h);
    for (int i = first; i < count && (last < 0 || i <= last); i++) DrawCard(i, ItemRect(i));
    DrawAbove();
}

void CardList::DrawCheck(const RECT& r, bool isOn, COLORREF color) {
    const float x = (r.left + r.right) / 2.f, y = (r.top + r.bottom) / 2.f, radius = (r.right - r.left) / 2.f;
    if (isOn) {
        canvas.Circle(x, y, radius, color);
        canvas.Text(theme::CheckFont(dpi), kCheckGlyph, r, RGB(255, 255, 255), DT_CENTER | DT_VCENTER);
    } else {
        canvas.Circle(x, y, radius - F(1), theme::Faint, 255, F(1.5f));
    }
}

void CardList::OnMove(POINT p, WPARAM keys) {
    if (OnDrag(p, keys)) return;
    if (!isTracking) {
        TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, hwnd, 0};
        isTracking = TrackMouseEvent(&t) != 0;
    }
    const int over = IndexAt(p.y);
    if (over == hoverIndex) return;
    hoverIndex = over;
    Invalidate();
}

LRESULT CALLBACK CardList::Proc(HWND hw, UINT m, WPARAM wp, LPARAM lp) {
    CardList* self;
    if (m == WM_NCCREATE) {
        self = (CardList*)((CREATESTRUCTW*)lp)->lpCreateParams;
        self->hwnd = hw;
        SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)self);
    } else {
        self = (CardList*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    }
    return self ? self->On(m, wp, lp) : DefWindowProcW(hw, m, wp, lp);
}

LRESULT CardList::On(UINT m, WPARAM wp, LPARAM lp) {
    const POINT p = {(short)LOWORD(lp), (short)HIWORD(lp)};
    switch (m) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (canvas.Ensure(w, h)) {
            Paint();
            canvas.Present(dc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (canvas.Ensure(w, h)) {
            Paint();
            canvas.Present((HDC)wp);
        }
        return 0;
    case WM_SIZE:
        w = LOWORD(lp);
        h = HIWORD(lp);
        UpdateScrollbar();
        Invalidate();
        return 0;
    case WM_LBUTTONDOWN:
        OnDown(p);
        return 0;
    case WM_LBUTTONDBLCLK:
        OnDoubleClick(p);
        return 0;
    case WM_MOUSEMOVE:
        OnMove(p, wp);
        return 0;
    case WM_LBUTTONUP:
        OnUp(wp);
        return 0;
    case WM_CAPTURECHANGED:
        if ((HWND)lp != hwnd && !util::KeepDragOnCaptureLoss()) OnCaptureLost();
        return 0;
    case WM_RBUTTONUP:
        OnRightClick(p);
        return 0;
    case WM_MOUSELEAVE:
        isTracking = false;
        if (hoverIndex != -1) {
            hoverIndex = -1;
            Invalidate();
        }
        return 0;
    case WM_MOUSEWHEEL:  // one card per notch; touchpads send smaller deltas
        ScrollTo(scrollY - GET_WHEEL_DELTA_WPARAM(wp) * ItemH() / WHEEL_DELTA);
        return 0;
    case WM_VSCROLL:
        OnVScroll(LOWORD(wp));
        return 0;
    case WM_DESTROY:
        canvas.Free();
        return 0;
    case WM_NCDESTROY: {
        HWND was = hwnd;
        SetWindowLongPtrW(was, GWLP_USERDATA, 0);
        hwnd = nullptr;
        return DefWindowProcW(was, m, wp, lp);
    }
    }
    return DefWindowProcW(hwnd, m, wp, lp);
}

}  // namespace edit
