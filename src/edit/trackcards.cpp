#include "trackcards.h"
#include "cardlist.h"
#include "segcards.h"

namespace edit {

namespace {

const int kLoudest = 200;  // percent, the right end of a slider; its middle is 100

int Percent(double volume) { return (int)std::lround(volume * 100); }

// "Discord", or "Audio 2" for a track without a name.
std::wstring NameOf(const MediaInfo& m, const StreamInfo& s) {
    if (!s.title.empty()) return s.title;
    if (s.isCoverArt) return L"Cover picture";
    int number = 0, count = 0;
    for (const auto& other : m.streams) {
        if (other.type != s.type || other.isCoverArt) continue;
        count++;
        if (other.index <= s.index) number++;
    }
    const std::wstring kind = s.type == "video"        ? L"Video"
                              : s.type == "audio"      ? L"Audio"
                              : s.type == "subtitle"   ? L"Subtitles"
                              : s.type == "attachment" ? L"Attachment"
                                                       : L"Data";
    return count > 1 ? kind + L" " + std::to_wstring(number) : kind;
}

}  // namespace

struct TrackCards::Impl : CardList {
    TrackCards& tc;
    int dragged = -1;  // the card whose slider is held
    double volumeBefore = 1;

    explicit Impl(TrackCards& t) : tc(t) {}

    MediaInfo* Media() const { return tc.media ? tc.media->get() : nullptr; }
    StreamInfo* At(int index) const {
        MediaInfo* m = Media();
        return m && index >= 0 && index < (int)m->streams.size() ? &m->streams[index] : nullptr;
    }
    static bool HasSlider(const StreamInfo& s) { return s.type == "audio" && s.keep; }

    RECT CheckRect(const RECT& item) const {
        const int s = S(20), x = item.left + S(20), y = item.top + (ItemH() - s) / 2;
        return {x, y, x + s, y + s};
    }
    // The lower half of a card. The middle of the slider's knob goes from its left to its right.
    RECT SliderRect(const RECT& item) const {
        return {CheckRect(item).right + S(14), item.top + ItemH() / 2, item.right - S(24), item.bottom - S(6)};
    }
    bool IsOnSlider(int index, POINT p) const {
        const StreamInfo* s = At(index);
        RECT r = SliderRect(ItemRect(index));
        InflateRect(&r, S(8), 0);  // the knob sticks out at both ends
        return s && HasSlider(*s) && PtInRect(&r, p);
    }

    std::wstring About(const StreamInfo& s) const {
        if (Media()->IsMixedAnew(s)) return L"mixed anew from what is ticked";
        if (Media()->IsLeftOut(s)) return L"heard when Microphone is off";
        return s.Details();
    }

    void DrawCard(int index, const RECT& item) override {
        const StreamInfo* s = At(index);
        if (!s) return;
        canvas.Round(CardRect(item), F(8), index == hoverIndex || index == dragged ? theme::CardHover : theme::Card);
        DrawCheck(CheckRect(item), s->keep, theme::Accent);

        const COLORREF bright = s->keep ? theme::Text : theme::Faint, dim = s->keep ? theme::Dim : theme::Faint;
        const HFONT font = theme::UiFont(dpi), small = theme::SmallFont(dpi);
        const UINT flags = DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS;
        const std::wstring name = NameOf(*Media(), *s);
        const RECT lower = SliderRect(item);
        RECT upper = {lower.left, item.top + S(8), lower.right, lower.top};
        if (!HasSlider(*s)) {
            canvas.Text(font, name, upper, bright, flags);
            canvas.Text(small, About(*s), {lower.left, lower.top, lower.right, lower.bottom - S(4)}, dim, flags);
            return;
        }
        canvas.Text(font, std::to_wstring(Percent(s->volume)) + L"%", upper, s->volume == 1 ? theme::Dim : theme::Text,
                    DT_RIGHT | DT_VCENTER);
        upper.right -= S(44);
        canvas.Text(font, name, upper, bright, flags);
        upper.left += ui::TextSize(canvas.Dc(), font, name).cx + S(8);
        canvas.Text(small, About(*s), upper, dim, flags);
        DrawSlider(lower, s->volume);
    }

    void DrawSlider(const RECT& r, double volume) {
        const float left = (float)r.left, right = (float)r.right, y = (r.top + r.bottom) / 2.f, middle = (left + right) / 2;
        const float x = left + (right - left) * (float)volume * 100 / kLoudest;
        canvas.Round({middle - F(1), y - F(6), middle + F(1), y + F(6)}, F(1), theme::Faint);
        canvas.Round({left, y - F(2), right, y + F(2)}, F(2), theme::Border);
        canvas.Round({left, y - F(2), x, y + F(2)}, F(2), theme::Accent);
        canvas.Circle(x, y, F(6), theme::Text);
    }

    // ---- mouse ----
    void OnDown(POINT p) override {
        const int index = IndexAt(p.y);
        StreamInfo* s = At(index);
        if (!s) return;
        if (!IsOnSlider(index, p)) {
            s->keep = !s->keep;
            if (tc.changed) tc.changed();
            return;
        }
        dragged = index;
        volumeBefore = s->volume;
        SetCapture(hwnd);
        OnDrag(p, MK_LBUTTON);
    }

    void OnDoubleClick(POINT p) override {  // on a slider: back to 100 percent
        const int index = IndexAt(p.y);
        if (!IsOnSlider(index, p)) return OnDown(p);
        At(index)->volume = 1;
        if (tc.changed) tc.changed();
    }

    bool OnDrag(POINT p, WPARAM) override {
        StreamInfo* s = At(dragged);
        if (!s) return false;
        const RECT r = SliderRect(ItemRect(dragged));
        int percent = (int)std::lround((double)(p.x - r.left) * kLoudest / std::max(1L, r.right - r.left));
        if (std::abs(percent - 100) <= 3) percent = 100;  // easy to find again
        s->volume = std::clamp(percent, 0, kLoudest) / 100.0;
        Invalidate();
        return true;
    }

    void OnUp(WPARAM) override {
        const StreamInfo* s = At(std::exchange(dragged, -1));  // before ReleaseCapture, so WM_CAPTURECHANGED sees no drag
        if (GetCapture() == hwnd) ReleaseCapture();
        if (!s) return;
        Invalidate();
        if (s->volume != volumeBefore && tc.changed) tc.changed();
    }

    void OnCaptureLost() override { OnUp(0); }
};

bool TrackCards::Create(HINSTANCE inst, HWND parent) {
    impl_ = std::make_unique<Impl>(*this);
    if (!impl_->Create(inst, parent, L"FastPlay.EditTrackCards")) return false;
    Refresh();
    return true;
}

TrackCards::TrackCards() = default;
TrackCards::~TrackCards() = default;

HWND TrackCards::Hwnd() const { return impl_ ? impl_->hwnd : nullptr; }

void TrackCards::SetDpi(int dpi) {
    if (impl_) impl_->SetDpi(dpi);
}

void TrackCards::Refresh() {
    if (!impl_) return;
    impl_->dragged = -1;
    impl_->SetCount(impl_->Media() ? (int)impl_->Media()->streams.size() : 0);
}

}  // namespace edit
