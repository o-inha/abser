#pragma once
#include <windows.h>
#include <functional>
#include "video.h"

namespace abser {
// The Media Engine always owns the same rendering HWND. A clipping parent
// carries it and the controls between the app and a borderless owned popup.
class PlayerView {
  public:
    void create(HWND owner, VideoPlayer& player);
    void hide();
    void place(RECT box, RECT clip, RECT picture, bool docked, bool synced, int maxHeight, UINT dpi);
    void tick(const AudioSnapshot& state);
    bool enlarged() const { return expanded; }
    HWND surface{};
    std::function<void()> relayout;
    std::function<HWND()> browser;

  private:
    HWND owner{}, clipWindow{}, overflow{}, bar{}, zoom{}, status{};
    VideoPlayer* player{};
    bool expanded = false, sticky = false, dragging = false, hover = false;
    UINT dpi = 96, oldDpi = 0;
    double duration = 0, fraction = 0;
    ULONGLONG lastSeek = 0;
    int scale(int n) const { return MulDiv(n, dpi, 96); }
    bool wantsLarge = false; // Session preference, survives hiding and replacing the source.
    void collapse();
    void toggle();
    void scrub(int x, bool precise);
    void updateHover();
    // A user-set height is kept in logical pixels for this app session.
    int preferredHeight = 0, minimum = 0, maximum = 0;
    bool extendsRight = true;
    HWND sizing{};
    int grabX = 0, grabHeight = 0;
    ULONGLONG lastResize = 0;
    bool onOuterEdge(POINT screen) const;
    void resizeFromEdge(int screenX, bool final);
    RECT enlargedBounds(RECT picture, int maxHeight);
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};
} // namespace abser
