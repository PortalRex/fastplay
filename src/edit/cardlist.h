// The scrolling list of cards behind the Segments and Tracks tabs, owner-drawn with GDI; only visible cards are drawn. What is
// on a card and what the mouse does with it is up to the list that derives from this.
#pragma once
#include "uicanvas.h"

namespace edit {

struct CardList {
    HWND hwnd = nullptr;
    int dpi = 96, w = 0, h = 0;
    int count = 0, scrollY = 0, hoverIndex = -1;
    ui::Canvas canvas;

    CardList() = default;
    CardList(const CardList&) = delete;
    CardList& operator=(const CardList&) = delete;
    virtual ~CardList();

    bool Create(HINSTANCE inst, HWND parent, const wchar_t* className);
    void SetDpi(int dpi);
    void SetCount(int count);  // also after the cards' contents changed
    void EnsureVisible(int index);
    void ScrollTo(int y);
    void Invalidate();

    int S(int v) const { return MulDiv(v, dpi, 96); }
    float F(float v) const { return v * dpi / 96.f; }
    int ItemH() const { return S(58); }
    int Top() const { return S(4); }
    int ContentH() const { return count * ItemH() + S(8); }
    int MaxScroll() const { return std::max(0, ContentH() - h); }
    RECT ItemRect(int index) const;
    ui::RectF CardRect(const RECT& item) const;  // the card in its place, which has a margin around it
    int IndexAt(int y) const;                    // -1 = none
    // The round check mark of a card, or the empty circle for one that is left out.
    void DrawCheck(const RECT& r, bool isOn, COLORREF color);

    virtual void DrawCard(int index, const RECT& item) = 0;
    virtual void DrawAbove() {}  // on top of all cards
    virtual void OnDown(POINT) {}
    virtual void OnDoubleClick(POINT p) { OnDown(p); }
    virtual bool OnDrag(POINT, WPARAM /*keys*/) { return false; }  // the mouse moves; true = something is being dragged
    virtual void OnUp(WPARAM /*keys*/) {}
    virtual void OnCaptureLost() {}
    virtual void OnRightClick(POINT) {}

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT On(UINT m, WPARAM wp, LPARAM lp);
    void Paint();
    void UpdateScrollbar();
    void OnMove(POINT p, WPARAM keys);
    void OnVScroll(int code);
    bool isTracking = false;  // Windows tells when the mouse leaves
};

}  // namespace edit
