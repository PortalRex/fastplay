// The Tracks tab's list: a card for each picture, sound and subtitle track with a check mark (exported or not), and for a
// ticked sound track a slider that says how loud it is.
#pragma once
#include "common.h"

namespace edit {

class TrackCards {
public:
    bool Create(HINSTANCE inst, HWND parent);
    HWND Hwnd() const;
    void SetDpi(int dpi);
    void Refresh();  // other tracks, ticks or volumes

    const std::shared_ptr<MediaInfo>* media = nullptr;  // the editor's; clicks change the ticks and volumes in it
    std::function<void()> changed;                      // after a tick, and once a slider is let go

    TrackCards();   // defined in trackcards.cpp (= default) so Impl stays private
    ~TrackCards();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace edit
